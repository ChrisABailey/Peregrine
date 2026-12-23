// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_mbtiles_cut.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <vector>

#include "fvkit/detail/sqlite.h"

namespace fs = std::filesystem;

namespace fv {
namespace pack {

using detail::SqliteDb;
using detail::SqliteStmt;

TileRange TilesCovering(const PackBounds& b, int z) {
  const int n = 1 << z;
  auto clamp = [n](int v) { return std::max(0, std::min(n - 1, v)); };
  auto x_of = [n](double lon) { return static_cast<int>(std::floor((lon + 180.0) / 360.0 * n)); };
  auto xyz_y_of = [n](double lat) {
    lat = std::max(-85.0511287798, std::min(85.0511287798, lat));
    const double r = lat * M_PI / 180.0;
    const double y = (1.0 - std::log(std::tan(r) + 1.0 / std::cos(r)) / M_PI) / 2.0;
    return static_cast<int>(std::floor(y * n));
  };
  TileRange t;
  t.x0 = clamp(x_of(b.west));
  t.x1 = clamp(x_of(b.east));
  // XYZ counts rows from the north, TMS from the south, so the ends swap.
  const int y_north = clamp(xyz_y_of(b.north));
  const int y_south = clamp(xyz_y_of(b.south));
  t.y0 = n - 1 - y_south;
  t.y1 = n - 1 - y_north;
  return t;
}

Status CutMbtiles(const std::string& src, const std::string& dst, const PackBounds& bounds,
                  const MbtilesCutOptions& options, MbtilesCutResult* result,
                  const std::function<bool(double)>& progress) {
  if (!bounds.Valid()) return Status::Error(kInvalidArg, "invalid bounds " + bounds.ToString());
  if (!fs::is_regular_file(src)) return Status::Error(kNotFound, "no such tiles file: " + src);

  SqliteDb in;
  Status st = in.OpenReadOnly(src);
  if (!st.ok()) return st;

  std::map<std::string, std::string> meta;
  {
    SqliteStmt q;
    st = q.Prepare(in, "SELECT name, value FROM metadata");
    if (!st.ok()) return st;
    while (q.Step(&st)) meta[q.ColText(0)] = q.ColText(1);
    if (!st.ok()) return st;
  }
  std::vector<int> zooms;
  {
    SqliteStmt q;
    st = q.Prepare(in, "SELECT DISTINCT zoom_level FROM tiles ORDER BY zoom_level");
    if (!st.ok()) return st;
    while (q.Step(&st)) zooms.push_back(static_cast<int>(q.ColInt64(0)));
    if (!st.ok()) return st;
  }
  if (zooms.empty()) return Status::Error(kInvalidArg, src + " has no tiles");
  const int zmin = options.min_zoom >= 0 ? options.min_zoom : zooms.front();
  const int zmax = options.max_zoom >= 0 ? options.max_zoom : zooms.back();

  std::error_code ec;
  fs::remove(dst, ec);
  SqliteDb out;
  st = out.Open(dst);
  if (!st.ok()) return st;
  auto fail = [&](Status s) {
    out.Close();
    std::error_code e;
    fs::remove(dst, e);
    return s;
  };
  for (const char* sql :
       {"PRAGMA journal_mode=OFF", "PRAGMA synchronous=OFF",
        "CREATE TABLE metadata (name text, value text, UNIQUE (name))",
        "CREATE TABLE tiles (zoom_level integer, tile_column integer, tile_row integer, "
        "tile_data blob)",
        "CREATE UNIQUE INDEX tile_index on tiles (zoom_level, tile_column, tile_row)",
        "BEGIN"}) {
    st = out.Exec(sql);
    if (!st.ok()) return fail(st);
  }

  SqliteStmt sel, ins;
  st = sel.Prepare(in,
                   "SELECT tile_column, tile_row, tile_data FROM tiles WHERE zoom_level=? AND "
                   "tile_column BETWEEN ? AND ? AND tile_row BETWEEN ? AND ?");
  if (!st.ok()) return fail(st);
  st = ins.Prepare(out, "INSERT INTO tiles VALUES (?,?,?,?)");
  if (!st.ok()) return fail(st);

  MbtilesCutResult r;
  for (size_t zi = 0; zi < zooms.size(); ++zi) {
    const int z = zooms[zi];
    if (z < zmin || z > zmax) continue;
    const TileRange t = TilesCovering(bounds, z);
    sel.Reset();
    sel.BindInt64(1, z);
    sel.BindInt64(2, t.x0);
    sel.BindInt64(3, t.x1);
    sel.BindInt64(4, t.y0);
    sel.BindInt64(5, t.y1);
    int64_t kept = 0;
    while (sel.Step(&st)) {
      ins.Reset();
      ins.BindInt64(1, z);
      ins.BindInt64(2, sel.ColInt64(0));
      ins.BindInt64(3, sel.ColInt64(1));
      ins.BindBlob(4, sel.ColBlob(2), static_cast<size_t>(sel.ColBytes(2)));
      Status ist;
      ins.Step(&ist);
      if (!ist.ok()) return fail(ist);
      ++kept;
    }
    if (!st.ok()) return fail(st);
    if (kept > 0) {
      if (r.min_zoom < 0) r.min_zoom = z;
      r.max_zoom = z;
    }
    r.tiles += kept;
    if (progress && !progress(double(zi + 1) / double(zooms.size()))) {
      return fail(Status::Error(kInterrupted, "cancelled"));
    }
  }
  if (r.tiles == 0) {
    return fail(Status::Error(kInvalidArg, "the box selects no tiles in " + src));
  }

  char buf[160];
  meta["bounds"] = bounds.ToString();
  const GeoPoint c = bounds.Center();
  std::snprintf(buf, sizeof buf, "%.6f,%.6f,%d", c.lon, c.lat, r.max_zoom);
  meta["center"] = buf;
  meta["minzoom"] = std::to_string(r.min_zoom);
  meta["maxzoom"] = std::to_string(r.max_zoom);
  if (!options.name.empty()) meta["name"] = options.name;
  SqliteStmt mi;
  st = mi.Prepare(out, "INSERT INTO metadata VALUES (?,?)");
  if (!st.ok()) return fail(st);
  for (const auto& [k, v] : meta) {
    mi.Reset();
    mi.BindText(1, k);
    mi.BindText(2, v);
    Status mst;
    mi.Step(&mst);
    if (!mst.ok()) return fail(mst);
  }
  sel.Finalize();
  ins.Finalize();
  mi.Finalize();
  st = out.Exec("COMMIT");
  if (!st.ok()) return fail(st);
  st = out.Exec("VACUUM");
  if (!st.ok()) return fail(st);
  out.Close();
  if (result) *result = r;
  return Status::Ok();
}

}  // namespace pack
}  // namespace fv
