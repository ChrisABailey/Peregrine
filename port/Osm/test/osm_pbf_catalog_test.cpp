// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * `.osm.pbf` files in the OSM catalog format: header and full-read bounds,
 * tile provenance and status, and how derived tile sets fold into their pbf's
 * row. Fixtures are copied or written into a temp folder; testdata/ is only
 * read.
 */

#include <gtest/gtest.h>
#include <sys/stat.h>
#include <zlib.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <protozero/pbf_writer.hpp>
#include <string>
#include <vector>

#ifdef _WIN32
#include <sys/utime.h>
#else
#include <utime.h>
#endif

#include "fv_osm_format.h"
#include "fv_osm_pbf_header.h"
#include "fv_osm_provenance.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/detail/sqlite.h"
#include "fvkit/formats/registry.h"

namespace fs = std::filesystem;

namespace {

std::string OsmTestData(const std::string& name) {
  const char* d = std::getenv("FVW_TESTDATA_DIR");
  if (d == nullptr) return {};
  const fs::path p = fs::path(d) / "OSM" / name;
  return fs::exists(p) ? p.string() : std::string();
}

/// A fresh folder under the system temp dir, removed at scope exit; also
/// clears the process-wide tile cache folder and expected profile names.
struct TempDir {
  fs::path path;
  explicit TempDir(const std::string& name) {
    path = fs::temp_directory_path() / ("fv_osm_pbf_" + name);
    fs::remove_all(path);
    fs::create_directories(path);
  }
  ~TempDir() {
    fv::SetOsmTileCacheDir(std::string());
    fv::SetOsmTileProfileNames(fv::OsmTileProfileNames());
    std::error_code ec;
    fs::remove_all(path, ec);
  }
  std::string operator/(const std::string& rel) const { return (path / rel).string(); }
};

struct Node {
  double lat, lon;
};

/// Appends one length-prefixed blob; the header blob is zlib-compressed, as
/// osmium writes it, the data blob raw.
void AppendBlob(std::string* file, const char* type, const std::string& payload, bool zlib) {
  std::string blob;
  {
    protozero::pbf_writer b(blob);
    if (zlib) {
      uLongf n = compressBound(static_cast<uLong>(payload.size()));
      std::string z(n, '\0');
      compress(reinterpret_cast<Bytef*>(&z[0]), &n, reinterpret_cast<const Bytef*>(payload.data()),
               static_cast<uLong>(payload.size()));
      z.resize(n);
      b.add_int32(2, static_cast<int32_t>(payload.size()));
      b.add_bytes(3, z);
    } else {
      b.add_bytes(1, payload);
    }
  }
  std::string header;
  {
    protozero::pbf_writer h(header);
    h.add_string(1, type);
    h.add_int32(3, static_cast<int32_t>(blob.size()));
  }
  const uint32_t n = static_cast<uint32_t>(header.size());
  const char be[4] = {static_cast<char>(n >> 24), static_cast<char>(n >> 16),
                      static_cast<char>(n >> 8), static_cast<char>(n)};
  file->append(be, 4);
  file->append(header);
  file->append(blob);
}

/// Writes a minimal `.osm.pbf`: a HeaderBlock (with `bbox` when given) and
/// one block of dense nodes.
void WriteTinyPbf(const std::string& path, const std::vector<Node>& nodes,
                  const fv::GeoRect* bbox) {
  std::string header_block;
  {
    protozero::pbf_writer hb(header_block);
    if (bbox != nullptr) {
      protozero::pbf_writer bb(hb, 1);
      bb.add_sint64(1, static_cast<int64_t>(bbox->ll.lon * 1e9));
      bb.add_sint64(2, static_cast<int64_t>(bbox->ur.lon * 1e9));
      bb.add_sint64(3, static_cast<int64_t>(bbox->ur.lat * 1e9));
      bb.add_sint64(4, static_cast<int64_t>(bbox->ll.lat * 1e9));
    }
    hb.add_string(4, "OsmSchema-V0.6");
    hb.add_string(4, "DenseNodes");
  }

  std::string block;
  {
    protozero::pbf_writer pb(block);
    {
      protozero::pbf_writer st(pb, 1);
      st.add_bytes(1, "");
    }
    protozero::pbf_writer group(pb, 2);
    protozero::pbf_writer dense(group, 2);
    std::vector<int64_t> ids, lats, lons;
    int64_t prev_id = 0, prev_lat = 0, prev_lon = 0;
    for (size_t i = 0; i < nodes.size(); ++i) {
      const int64_t id = static_cast<int64_t>(i) + 1;
      const int64_t lat = static_cast<int64_t>(std::llround(nodes[i].lat * 1e7));
      const int64_t lon = static_cast<int64_t>(std::llround(nodes[i].lon * 1e7));
      ids.push_back(id - prev_id);
      lats.push_back(lat - prev_lat);
      lons.push_back(lon - prev_lon);
      prev_id = id;
      prev_lat = lat;
      prev_lon = lon;
    }
    dense.add_packed_sint64(1, ids.begin(), ids.end());
    dense.add_packed_sint64(8, lats.begin(), lats.end());
    dense.add_packed_sint64(9, lons.begin(), lons.end());
  }

  std::string file;
  AppendBlob(&file, "OSMHeader", header_block, true);
  AppendBlob(&file, "OSMData", block, false);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(file.data(), static_cast<std::streamsize>(file.size()));
}

const std::vector<Node> kNodes = {{32.60, -80.10}, {32.65, -80.05}, {32.58, -80.12}};
const fv::GeoRect kHeaderBox{{32.5, -80.2}, {32.7, -79.9}};

/// Sets a file's modification time to `seconds` since the epoch.
void SetMtime(const std::string& path, int64_t seconds) {
#ifdef _WIN32
  struct _utimbuf t;
  t.actime = t.modtime = static_cast<time_t>(seconds);
  ASSERT_EQ(_utime(path.c_str(), &t), 0);
#else
  struct utimbuf t;
  t.actime = t.modtime = static_cast<time_t>(seconds);
  ASSERT_EQ(utime(path.c_str(), &t), 0);
#endif
}

/// Every metadata row of an .mbtiles.
std::map<std::string, std::string> Metadata(const std::string& mbtiles) {
  std::map<std::string, std::string> out;
  fv::detail::SqliteDb db;
  if (!db.OpenReadOnly(mbtiles).ok()) return out;
  fv::detail::SqliteStmt q;
  if (!q.Prepare(db, "SELECT name, value FROM metadata").ok()) return out;
  while (q.Step()) out[q.ColText(0)] = q.ColText(1);
  return out;
}

std::vector<fv::FrameInfo> Scan(const std::string& dir, fv::OsmFrameEnumerator* e) {
  std::vector<fv::FrameInfo> rows;
  const fv::Status s = e->Begin(dir);
  EXPECT_TRUE(s.ok()) << s.message;
  fv::FrameInfo f;
  while (e->Next(&f)) rows.push_back(f);
  return rows;
}

/// Copies testdata's kiawah.mbtiles to `to`; false (test skips) when absent.
bool CopyTileFixture(const std::string& to) {
  const std::string from = OsmTestData("kiawah.mbtiles");
  if (from.empty()) return false;
  fs::copy_file(from, to, fs::copy_options::overwrite_existing);
  return true;
}

void ExpectNear(const fv::GeoRect& a, const fv::GeoRect& b, double tol) {
  EXPECT_NEAR(a.ll.lat, b.ll.lat, tol);
  EXPECT_NEAR(a.ll.lon, b.ll.lon, tol);
  EXPECT_NEAR(a.ur.lat, b.ur.lat, tol);
  EXPECT_NEAR(a.ur.lon, b.ur.lon, tol);
}

}  // namespace

TEST(OsmPbfHeader, BboxComesFromTheHeader) {
  TempDir tmp("header");
  const std::string pbf = tmp / "box.osm.pbf";
  WriteTinyPbf(pbf, kNodes, &kHeaderBox);
  fv::GeoRect r;
  bool has = false;
  ASSERT_TRUE(fv::ReadPbfHeaderBounds(pbf, &r, &has).ok());
  ASSERT_TRUE(has);
  ExpectNear(r, kHeaderBox, 1e-9);
  fv::PbfBoundsSource from = fv::PbfBoundsSource::kFullRead;
  ASSERT_TRUE(fv::PbfBounds(pbf, &r, &from).ok());
  EXPECT_EQ(from, fv::PbfBoundsSource::kHeader);
}

TEST(OsmPbfHeader, NoBboxFallsBackToTheNodes) {
  TempDir tmp("nobbox");
  const std::string pbf = tmp / "nobox.osm.pbf";
  WriteTinyPbf(pbf, kNodes, nullptr);
  fv::GeoRect r;
  bool has = true;
  ASSERT_TRUE(fv::ReadPbfHeaderBounds(pbf, &r, &has).ok());
  EXPECT_FALSE(has);
  fv::PbfBoundsSource from = fv::PbfBoundsSource::kHeader;
  ASSERT_TRUE(fv::PbfBounds(pbf, &r, &from).ok());
  EXPECT_EQ(from, fv::PbfBoundsSource::kFullRead);
  ExpectNear(r, fv::GeoRect{{32.58, -80.12}, {32.65, -80.05}}, 1e-7);
}

// A cut keeps whole ways, so a few nodes lie far outside it.
TEST(OsmPbfHeader, DataBoundsLeaveOutTheStrayNodes) {
  TempDir tmp("stray");
  std::vector<Node> nodes;
  for (int r = 0; r < 100; ++r)
    for (int c = 0; c < 100; ++c) nodes.push_back({33.0 + r * 0.01, -85.0 + c * 0.01});
  nodes.push_back({33.5, -82.0});
  nodes.push_back({36.0, -84.5});
  const std::string pbf = tmp / "stray.osm.pbf";
  WriteTinyPbf(pbf, nodes, nullptr);
  fv::GeoRect r;
  fv::PbfBoundsSource from = fv::PbfBoundsSource::kHeader;
  ASSERT_TRUE(fv::PbfDataBounds(pbf, &r, &from).ok());
  EXPECT_EQ(from, fv::PbfBoundsSource::kFullRead);
  ExpectNear(r, fv::GeoRect{{33.0, -85.0}, {33.99, -84.01}}, 0.002);

  const fv::GeoRect box{{32, -86}, {37, -81}};
  WriteTinyPbf(pbf, nodes, &box);
  ASSERT_TRUE(fv::PbfDataBounds(pbf, &r, &from).ok());
  EXPECT_EQ(from, fv::PbfBoundsSource::kHeader);
  ExpectNear(r, box, 1e-9);
}

TEST(OsmPbfHeader, NotAPbfIsAnError) {
  TempDir tmp("notpbf");
  const std::string path = tmp / "junk.osm.pbf";
  std::ofstream(path) << "hello, not protobuf";
  fv::GeoRect r;
  bool has = false;
  EXPECT_FALSE(fv::ReadPbfHeaderBounds(path, &r, &has).ok());
}

// atlanta declares the box it was cut to; kiawah carries no header bbox, so its
// coverage is a full read and the box is osmium's data.bbox.
TEST(OsmPbfCatalog, KiawahAndAtlantaAreCatalogued) {
  const std::string kiawah = OsmTestData("kiawah.osm.pbf");
  const std::string atlanta = OsmTestData("atlanta.osm.pbf");
  if (kiawah.empty() || atlanta.empty()) GTEST_SKIP() << "no kiawah/atlanta .osm.pbf";
  TempDir tmp("two");
  fs::create_symlink(kiawah, tmp / "kiawah.osm.pbf");
  fs::create_symlink(atlanta, tmp / "atlanta.osm.pbf");

  fv::OsmFrameEnumerator e;
  const auto rows = Scan(tmp.path.string(), &e);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(e.pbf_header_bounds(), 1u);
  EXPECT_EQ(e.pbf_full_reads(), 1u);
  EXPECT_EQ(e.pbf_hashes(), 0u);

  const fv::FrameInfo& a = rows[0];  // sorted by path: atlanta.mbtiles first
  const fv::FrameInfo& k = rows[1];
  EXPECT_EQ(a.series_key, "atlanta");
  EXPECT_EQ(k.series_key, "kiawah");
  ExpectNear(a.bounds, fv::GeoRect{{33.613669, -84.564962}, {33.939148, -84.110330}}, 1e-7);
  ExpectNear(k.bounds, fv::GeoRect{{32.5089149, -80.2401359}, {32.7859, -79.9146445}}, 1e-7);
  EXPECT_EQ(k.tile_status, "missing");
  EXPECT_EQ(k.path, tmp / "kiawah.mbtiles");
  EXPECT_EQ(k.source_path, tmp / "kiawah.osm.pbf");
  EXPECT_EQ(k.size_bytes, static_cast<int64_t>(fs::file_size(kiawah)));
  EXPECT_EQ(k.scale, 0.0);
}

TEST(OsmPbfCatalog, HeaderBoundsNeedNoFullRead) {
  TempDir tmp("headerscan");
  WriteTinyPbf(tmp / "box.osm.pbf", kNodes, &kHeaderBox);
  fv::OsmFrameEnumerator e;
  const auto rows = Scan(tmp.path.string(), &e);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(e.pbf_header_bounds(), 1u);
  EXPECT_EQ(e.pbf_full_reads(), 0u);
  ExpectNear(rows[0].bounds, kHeaderBox, 1e-9);
}

TEST(OsmPbfCatalog, MissingThenCurrentWithTheTilesFoldedIn) {
  TempDir tmp("fold");
  const std::string pbf = tmp / "kiawah.osm.pbf";
  WriteTinyPbf(pbf, kNodes, &kHeaderBox);
  {
    fv::OsmFrameEnumerator e;
    const auto rows = Scan(tmp.path.string(), &e);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].tile_status, "missing");
    EXPECT_FALSE(fs::exists(rows[0].path)) << "a scan builds nothing";
  }

  const std::string tiles = tmp / "kiawah.mbtiles";
  if (!CopyTileFixture(tiles)) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  fv::TileProvenance prov;
  ASSERT_TRUE(fv::MakeTileProvenance(pbf, "process-peregrine.lua", "config-peregrine.json", &prov).ok());
  ASSERT_TRUE(fv::WriteTileProvenance(tiles, prov).ok());

  fv::OsmFrameEnumerator e;
  const auto rows = Scan(tmp.path.string(), &e);
  ASSERT_EQ(rows.size(), 1u) << "the derived tiles are the pbf's row, not a second one";
  EXPECT_EQ(rows[0].tile_status, "current");
  EXPECT_EQ(rows[0].path, tiles);
  EXPECT_EQ(rows[0].source_path, pbf);
  EXPECT_EQ(rows[0].series_key, "kiawah");
  ExpectNear(rows[0].bounds, kHeaderBox, 1e-9);
  EXPECT_EQ(rows[0].size_bytes, static_cast<int64_t>(fs::file_size(pbf)));
  EXPECT_EQ(e.pbf_hashes(), 0u) << "size and mtime match, so nothing is hashed";

  // The catalog keeps both new columns.
  fv::ClearFormatRegistryForTest();
  fv::RegisterOsmFormat();
  fv::Catalog cat;
  ASSERT_TRUE(cat.Open(tmp / "catalog.sqlite").ok());
  int64_t src = 0;
  int added = 0;
  ASSERT_TRUE(cat.AddDataSource(tmp.path.string(), "osm", 0, &src).ok());
  ASSERT_TRUE(cat.Scan(src, &added).ok());
  EXPECT_EQ(added, 1);
  std::vector<fv::CoverageRow> cov;
  ASSERT_TRUE(cat.SelectByGeoRect(fv::GeoRect::World(), &cov).ok());
  ASSERT_EQ(cov.size(), 1u);
  EXPECT_EQ(cov[0].tile_status, "current");
  EXPECT_EQ(cov[0].source_path, pbf);
  EXPECT_EQ(cov[0].path, tiles);
  fv::ClearFormatRegistryForTest();
}

TEST(OsmPbfCatalog, ATouchedPbfStaysCurrentAndItsMtimeIsRewritten) {
  TempDir tmp("touch");
  const std::string pbf = tmp / "kiawah.osm.pbf";
  WriteTinyPbf(pbf, kNodes, &kHeaderBox);
  const std::string tiles = tmp / "kiawah.mbtiles";
  if (!CopyTileFixture(tiles)) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  fv::TileProvenance prov;
  ASSERT_TRUE(fv::MakeTileProvenance(pbf, "process-peregrine.lua", "config-peregrine.json", &prov).ok());
  ASSERT_TRUE(fv::WriteTileProvenance(tiles, prov).ok());
  const auto before = Metadata(tiles);

  const int64_t touched = prov.source_mtime + 1000;
  SetMtime(pbf, touched);

  fv::OsmFrameEnumerator e;
  const auto rows = Scan(tmp.path.string(), &e);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].tile_status, "current");
  EXPECT_EQ(e.pbf_hashes(), 1u);

  auto after = Metadata(tiles);
  EXPECT_EQ(after["fv_source_mtime"], std::to_string(touched));
  after["fv_source_mtime"] = before.at("fv_source_mtime");
  EXPECT_EQ(after, before) << "only the mtime row changes";

  // Now that the rows agree again, the next scan does not hash.
  fv::OsmFrameEnumerator again;
  Scan(tmp.path.string(), &again);
  EXPECT_EQ(again.pbf_hashes(), 0u);
}

TEST(OsmPbfCatalog, ChangedBytesAreStale) {
  TempDir tmp("stale");
  const std::string pbf = tmp / "kiawah.osm.pbf";
  WriteTinyPbf(pbf, kNodes, &kHeaderBox);
  const std::string tiles = tmp / "kiawah.mbtiles";
  if (!CopyTileFixture(tiles)) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  fv::TileProvenance prov;
  ASSERT_TRUE(fv::MakeTileProvenance(pbf, "p.lua", "c.json", &prov).ok());
  ASSERT_TRUE(fv::WriteTileProvenance(tiles, prov).ok());

  // Same size, different bytes: one node moves.
  std::vector<Node> moved = kNodes;
  moved[0].lat += 0.001;
  WriteTinyPbf(pbf, moved, &kHeaderBox);
  ASSERT_EQ(static_cast<int64_t>(fs::file_size(pbf)), prov.source_size);
  SetMtime(pbf, prov.source_mtime + 5);

  fv::TileCheck check;
  ASSERT_TRUE(fv::CheckTileStatus(pbf, tiles, &check).ok());
  EXPECT_EQ(check.status, fv::TileStatus::kStale);
  EXPECT_TRUE(check.hashed);
  EXPECT_EQ(check.recorded.profile, "p.lua");
  EXPECT_EQ(check.recorded.config, "c.json");

  fv::OsmFrameEnumerator e;
  const auto rows = Scan(tmp.path.string(), &e);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].tile_status, "stale");
  EXPECT_EQ(rows[0].path, tiles);
  EXPECT_EQ(Metadata(tiles).at("fv_source_mtime"), std::to_string(prov.source_mtime))
      << "a stale set's rows are left for the rebuild";
}

TEST(OsmPbfCatalog, HandBuiltTilesAreIndexedAsTodayAndPushTheBuildIntoTheCache) {
  TempDir tmp("handbuilt");
  const std::string pbf = tmp / "kiawah.osm.pbf";
  WriteTinyPbf(pbf, kNodes, &kHeaderBox);
  const std::string hand = tmp / "kiawah.mbtiles";
  if (!CopyTileFixture(hand)) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  std::ofstream(tmp / "other.mbtiles.partial") << "half a build";
  fv::SetOsmTileCacheDir(tmp / "cache");

  fv::OsmFrameEnumerator e;
  const auto rows = Scan(tmp.path.string(), &e);
  ASSERT_EQ(rows.size(), 2u) << "the .partial file is not catalogued";
  const fv::FrameInfo& built = rows[0].tile_status.empty() ? rows[1] : rows[0];
  const fv::FrameInfo& hand_row = rows[0].tile_status.empty() ? rows[0] : rows[1];

  EXPECT_EQ(hand_row.path, hand);
  EXPECT_EQ(hand_row.series_key, "kiawah");
  EXPECT_TRUE(hand_row.source_path.empty());
  EXPECT_TRUE(hand_row.tile_status.empty());
  EXPECT_TRUE(hand_row.bounds.Contains(fv::GeoPoint{32.61, -80.07}));

  EXPECT_EQ(built.tile_status, "missing");
  EXPECT_EQ(built.path, tmp / "cache/kiawah.mbtiles")
      << "a hand-built file owns the name beside the pbf";
  EXPECT_EQ(Metadata(hand).count("fv_source"), 0u) << "a hand-built file is never written";
}

TEST(OsmPbfCatalog, ARenamedPbfFindsItsTilesBySizeAndHash) {
  TempDir tmp("rename");
  fs::create_directories(tmp.path / "data");
  fs::create_directories(tmp.path / "cache");
  const std::string pbf = tmp / "data/us-south-261129.osm.pbf";
  WriteTinyPbf(pbf, kNodes, &kHeaderBox);
  const std::string tiles = tmp / "cache/us-south.mbtiles";
  if (!CopyTileFixture(tiles)) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  fv::TileProvenance prov;
  ASSERT_TRUE(fv::MakeTileProvenance(pbf, "p.lua", "c.json", &prov).ok());
  prov.source = tmp / "data/us-south-261028.osm.pbf";  // the name it had
  ASSERT_TRUE(fv::WriteTileProvenance(tiles, prov).ok());
  fv::SetOsmTileCacheDir(tmp / "cache");

  fv::OsmFrameEnumerator e;
  const auto rows = Scan(tmp / "data", &e);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].series_key, "us-south-261129");
  EXPECT_EQ(rows[0].path, tiles);
  EXPECT_EQ(rows[0].tile_status, "current");
  EXPECT_EQ(e.pbf_hashes(), 1u);

  // A recorded size that differs is not hashed against.
  prov.source_size += 1;
  ASSERT_TRUE(fv::WriteTileProvenance(tiles, prov).ok());
  fv::OsmFrameEnumerator e2;
  const auto rows2 = Scan(tmp / "data", &e2);
  ASSERT_EQ(rows2.size(), 1u);
  EXPECT_EQ(rows2[0].tile_status, "missing");
  EXPECT_EQ(e2.pbf_hashes(), 0u);
}

TEST(OsmPbfCatalog, TileStatusWithoutTilesIsMissing) {
  TempDir tmp("status");
  const std::string pbf = tmp / "a.osm.pbf";
  WriteTinyPbf(pbf, kNodes, &kHeaderBox);
  fv::TileCheck check;
  ASSERT_TRUE(fv::CheckTileStatus(pbf, tmp / "a.mbtiles", &check).ok());
  EXPECT_EQ(check.status, fv::TileStatus::kMissing);
  EXPECT_STREQ(fv::TileStatusName(fv::TileStatus::kCurrent), "current");
}

/// The status of the one row whose source is a pbf, scanning `dir`.
std::string PbfRowStatus(const std::string& dir) {
  fv::OsmFrameEnumerator e;
  for (const fv::FrameInfo& f : Scan(dir, &e))
    if (!f.source_path.empty()) return f.tile_status;
  return "no pbf row";
}

// A derived set recorded with another profile or config is stale; a
// hand-built set beside it is indexed unchanged; an empty expected name is
// not compared.
TEST(OsmPbfCatalog, ProfileOrConfigChangeMarksDerivedSetsStale) {
  TempDir tmp("profile");
  const std::string pbf = tmp / "kiawah.osm.pbf";
  WriteTinyPbf(pbf, kNodes, &kHeaderBox);
  const std::string tiles = tmp / "kiawah.mbtiles";
  const std::string hand = tmp / "other.mbtiles";
  if (!CopyTileFixture(tiles) || !CopyTileFixture(hand))
    GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  fv::TileProvenance prov;
  ASSERT_TRUE(fv::MakeTileProvenance(pbf, "process-peregrine.lua", "config-peregrine.json", &prov).ok());
  ASSERT_TRUE(fv::WriteTileProvenance(tiles, prov).ok());
  const auto hand_before = Metadata(hand);

  fv::OsmTileProfileNames names{"process-peregrine.lua", "config-peregrine.json",
                                "config-peregrine.json"};
  fv::SetOsmTileProfileNames(names);
  EXPECT_EQ(PbfRowStatus(tmp.path.string()), "current");

  names.profile = "process-custom.lua";
  fv::SetOsmTileProfileNames(names);
  EXPECT_EQ(PbfRowStatus(tmp.path.string()), "stale") << "profile changed";

  names.profile = "process-peregrine.lua";
  names.config = "config-custom.json";
  fv::SetOsmTileProfileNames(names);
  EXPECT_EQ(PbfRowStatus(tmp.path.string()), "stale") << "config changed";

  fv::SetOsmTileProfileNames(fv::OsmTileProfileNames{"process-custom.lua", "", ""});
  EXPECT_EQ(PbfRowStatus(tmp.path.string()), "stale");
  fv::SetOsmTileProfileNames(fv::OsmTileProfileNames{"", "config-peregrine.json", ""});
  EXPECT_EQ(PbfRowStatus(tmp.path.string()), "current") << "empty profile name is not compared";

  fv::OsmFrameEnumerator e;
  fv::SetOsmTileProfileNames(fv::OsmTileProfileNames{"process-custom.lua", "config-custom.json", ""});
  bool saw_hand = false;
  for (const fv::FrameInfo& f : Scan(tmp.path.string(), &e)) {
    if (f.path != hand) continue;
    saw_hand = true;
    EXPECT_TRUE(f.tile_status.empty()) << "a hand-built set has no tile status";
    EXPECT_TRUE(f.source_path.empty());
  }
  EXPECT_TRUE(saw_hand);
  EXPECT_EQ(Metadata(hand), hand_before) << "a hand-built file is never written";
}

// A set written before fv_config was recorded counts as the default config.
TEST(OsmPbfCatalog, NoRecordedConfigCountsAsTheDefault) {
  TempDir tmp("noconfig");
  const std::string pbf = tmp / "kiawah.osm.pbf";
  WriteTinyPbf(pbf, kNodes, &kHeaderBox);
  const std::string tiles = tmp / "kiawah.mbtiles";
  if (!CopyTileFixture(tiles)) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  fv::TileProvenance prov;
  ASSERT_TRUE(fv::MakeTileProvenance(pbf, "process-peregrine.lua", "", &prov).ok());
  ASSERT_TRUE(fv::WriteTileProvenance(tiles, prov).ok());
  {
    fv::detail::SqliteDb db;
    ASSERT_TRUE(db.Open(tiles).ok());
    ASSERT_TRUE(db.Exec("DELETE FROM metadata WHERE name = 'fv_config'").ok());
  }
  ASSERT_EQ(Metadata(tiles).count("fv_config"), 0u);

  fv::SetOsmTileProfileNames(fv::OsmTileProfileNames{"process-peregrine.lua", "config-peregrine.json",
                                                     "config-peregrine.json"});
  EXPECT_EQ(PbfRowStatus(tmp.path.string()), "current");
  fv::SetOsmTileProfileNames(fv::OsmTileProfileNames{"process-peregrine.lua", "config-custom.json",
                                                     "config-peregrine.json"});
  EXPECT_EQ(PbfRowStatus(tmp.path.string()), "stale");
}

// The us-south extract is 4 GB: the scan must read its header only.
TEST(OsmPbfCatalog, UsSouthScanReadsTheHeaderOnly) {
  const std::string pbf = OsmTestData("us-south-261129.osm.pbf");
  if (pbf.empty()) GTEST_SKIP() << "no testdata/OSM/us-south-261129.osm.pbf";
  fv::OsmFrameEnumerator e;
  const auto start = std::chrono::steady_clock::now();
  const auto rows = Scan(pbf, &e);
  const double ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(e.pbf_header_bounds(), 1u);
  EXPECT_EQ(e.pbf_full_reads(), 0u);
  EXPECT_EQ(e.pbf_hashes(), 0u);
  EXPECT_EQ(rows[0].tile_status, "missing");
  ExpectNear(rows[0].bounds, fv::GeoRect{{24.02672, -106.6494}, {40.64636, -71.50981}}, 1e-4);
  std::printf("us-south scan: %.1f ms\n", ms);
}
