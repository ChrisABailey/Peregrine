// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_mbtiles_cut.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <map>

#include "pack_test_util.h"

namespace fv {
namespace pack {
namespace {

using test::Kiawah;
using test::ScratchDir;

std::map<std::string, std::string> Metadata(const std::string& path) {
  detail::SqliteDb db;
  EXPECT_TRUE(db.OpenReadOnly(path).ok());
  detail::SqliteStmt q;
  EXPECT_TRUE(q.Prepare(db, "SELECT name, value FROM metadata").ok());
  std::map<std::string, std::string> out;
  while (q.Step()) out[q.ColText(0)] = q.ColText(1);
  return out;
}

int64_t Count(const std::string& path, const std::string& where = "1") {
  detail::SqliteDb db;
  EXPECT_TRUE(db.OpenReadOnly(path).ok());
  detail::SqliteStmt q;
  EXPECT_TRUE(q.Prepare(db, ("SELECT count(*) FROM tiles WHERE " + where).c_str()).ok());
  return q.Step() ? q.ColInt64(0) : -1;
}

TEST(MbtilesCut, CoveringMatchesTheWebMercatorGrid) {
  // Values from port/tools/mbtiles_cut.py for the Kiawah box.
  TileRange t = TilesCovering(Kiawah(), 0);
  EXPECT_EQ(t.x0, 0);
  EXPECT_EQ(t.x1, 0);
  EXPECT_EQ(t.y0, 0);
  EXPECT_EQ(t.y1, 0);
  t = TilesCovering(Kiawah(), 10);
  EXPECT_EQ(t.x0, 283);
  EXPECT_EQ(t.x1, 284);
  // XYZ row 413 at z10; TMS = 1023 - XYZ.
  EXPECT_EQ(t.y0, 1023 - 413);
  EXPECT_EQ(t.y1, 1023 - 413);
}

TEST(MbtilesCut, CopiesOnlyIntersectingTilesAndRewritesMetadata) {
  ScratchDir dir;
  const std::string src = dir / "src.mbtiles", dst = dir / "cut.mbtiles";
  test::MakeMbtiles(src, Kiawah(), 8, 12);
  MbtilesCutResult r;
  ASSERT_TRUE(CutMbtiles(src, dst, Kiawah(), MbtilesCutOptions{}, &r).ok());
  int64_t expected = 0;
  for (int z = 8; z <= 12; ++z) {
    const TileRange t = TilesCovering(Kiawah(), z);
    expected += int64_t(t.x1 - t.x0 + 1) * (t.y1 - t.y0 + 1);
    EXPECT_EQ(Count(dst, "zoom_level=" + std::to_string(z) + " AND (tile_column<" +
                             std::to_string(t.x0) + " OR tile_column>" + std::to_string(t.x1) +
                             " OR tile_row<" + std::to_string(t.y0) + " OR tile_row>" +
                             std::to_string(t.y1) + ")"),
              0);
  }
  EXPECT_EQ(r.tiles, expected);
  EXPECT_EQ(Count(dst), expected);
  EXPECT_EQ(r.min_zoom, 8);
  EXPECT_EQ(r.max_zoom, 12);

  auto meta = Metadata(dst);
  EXPECT_EQ(meta["bounds"], "-80.170000,32.550000,-79.970000,32.670000");
  EXPECT_EQ(meta["center"], "-80.070000,32.610000,12");
  EXPECT_EQ(meta["minzoom"], "8");
  EXPECT_EQ(meta["maxzoom"], "12");
  EXPECT_EQ(meta["json"], "{\"vector_layers\":[]}");
  EXPECT_EQ(meta["format"], "pbf");
  EXPECT_EQ(meta["name"], "source");

  // Tile bytes are copied unchanged.
  detail::SqliteDb db;
  ASSERT_TRUE(db.OpenReadOnly(dst).ok());
  detail::SqliteStmt q;
  ASSERT_TRUE(q.Prepare(db, "SELECT zoom_level, tile_column, tile_row, tile_data FROM tiles").ok());
  while (q.Step()) {
    const std::string want = std::to_string(q.ColInt64(0)) + "/" + std::to_string(q.ColInt64(1)) +
                             "/" + std::to_string(q.ColInt64(2));
    EXPECT_EQ(std::string(static_cast<const char*>(q.ColBlob(3)), q.ColBytes(3)), want);
  }
}

TEST(MbtilesCut, NarrowsZoomsAndRenames) {
  ScratchDir dir;
  const std::string src = dir / "src.mbtiles", dst = dir / "cut.mbtiles";
  test::MakeMbtiles(src, Kiawah(), 8, 12);
  MbtilesCutOptions o;
  o.min_zoom = 9;
  o.max_zoom = 10;
  o.name = "Kiawah";
  MbtilesCutResult r;
  ASSERT_TRUE(CutMbtiles(src, dst, Kiawah(), o, &r).ok());
  EXPECT_EQ(r.min_zoom, 9);
  EXPECT_EQ(r.max_zoom, 10);
  EXPECT_EQ(Count(dst, "zoom_level<9 OR zoom_level>10"), 0);
  EXPECT_EQ(Metadata(dst)["name"], "Kiawah");
}

TEST(MbtilesCut, RefusesEmptySelectionAndCleansUpOnCancel) {
  ScratchDir dir;
  const std::string src = dir / "src.mbtiles", dst = dir / "cut.mbtiles";
  test::MakeMbtiles(src, Kiawah(), 10, 11);
  // Atlanta: no tiles of the source there at z10..11.
  const PackBounds atlanta{-84.61, 33.67, -84.25, 33.97};
  EXPECT_EQ(CutMbtiles(src, dst, atlanta, MbtilesCutOptions{}, nullptr).code, kInvalidArg);
  EXPECT_FALSE(std::filesystem::exists(dst));

  EXPECT_EQ(CutMbtiles(src, dst, Kiawah(), MbtilesCutOptions{}, nullptr,
                       [](double) { return false; })
                .code,
            kInterrupted);
  EXPECT_FALSE(std::filesystem::exists(dst));
  EXPECT_EQ(CutMbtiles(dir / "absent.mbtiles", dst, Kiawah(), MbtilesCutOptions{}, nullptr).code,
            kNotFound);
}

}  // namespace
}  // namespace pack
}  // namespace fv
