// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/** Derived tile provenance — see fv_osm_provenance.h. */

#include "fv_osm_provenance.h"

#include <sys/stat.h>
#include <sys/types.h>

#include <cstdlib>
#include <filesystem>
#include <utility>
#include <vector>

#include "fv_mbtiles.h"
#include "fvkit/detail/sqlite.h"
#include "fvkit/hash/xxhash64.h"

namespace fs = std::filesystem;

namespace fv {

namespace {

const char kSource[] = "fv_source";
const char kSize[] = "fv_source_size";
const char kMtime[] = "fv_source_mtime";
const char kHash[] = "fv_source_hash";
const char kProfile[] = "fv_profile";
const char kConfig[] = "fv_config";

int64_t ToInt64(const std::string& s) { return std::strtoll(s.c_str(), nullptr, 10); }

/// Builds the provenance from a metadata lookup.
template <typename Lookup>
void FillProvenance(const Lookup& get, TileProvenance* prov, bool* has) {
  *prov = TileProvenance();
  std::string v;
  *has = get(kSource, &v);
  if (!*has) return;
  prov->source = v;
  if (get(kSize, &v)) prov->source_size = ToInt64(v);
  if (get(kMtime, &v)) prov->source_mtime = ToInt64(v);
  if (get(kHash, &v)) prov->source_hash = v;
  if (get(kProfile, &v)) prov->profile = v;
  if (get(kConfig, &v)) prov->config = v;
}

/// Replaces `rows` in the metadata table in one transaction. Works whether or
/// not the table has a UNIQUE(name) constraint.
Status WriteMetadataRows(const std::string& mbtiles_path,
                         const std::vector<std::pair<std::string, std::string>>& rows) {
  std::error_code ec;
  if (!fs::is_regular_file(mbtiles_path, ec))
    return Status::Error(kNotFound, "no tile set at " + mbtiles_path);
  detail::SqliteDb db;
  Status s = db.Open(mbtiles_path);
  if (!s.ok()) return s;
  s = db.Exec("BEGIN IMMEDIATE");
  if (!s.ok()) return s;
  for (const auto& row : rows) {
    detail::SqliteStmt del;
    s = del.Prepare(db, "DELETE FROM metadata WHERE name=?");
    if (!s.ok()) break;
    del.BindText(1, row.first);
    del.Step(&s);
    if (!s.ok()) break;
    detail::SqliteStmt ins;
    s = ins.Prepare(db, "INSERT INTO metadata(name, value) VALUES(?,?)");
    if (!s.ok()) break;
    ins.BindText(1, row.first);
    ins.BindText(2, row.second);
    ins.Step(&s);
    if (!s.ok()) break;
  }
  if (!s.ok()) {
    db.Exec("ROLLBACK");
    return s;
  }
  return db.Exec("COMMIT");
}

}  // namespace

Status StatSourceFile(const std::string& path, int64_t* size, int64_t* mtime) {
#ifdef _WIN32
  struct _stat64 st;
  if (_stat64(path.c_str(), &st) != 0) return Status::Error(kNotFound, "cannot stat " + path);
#else
  struct stat st;
  if (stat(path.c_str(), &st) != 0) return Status::Error(kNotFound, "cannot stat " + path);
#endif
  if (size != nullptr) *size = static_cast<int64_t>(st.st_size);
  if (mtime != nullptr) *mtime = static_cast<int64_t>(st.st_mtime);
  return Status::Ok();
}

Status MakeTileProvenance(const std::string& pbf_path, const std::string& profile,
                          const std::string& config, TileProvenance* prov) {
  if (prov == nullptr) return Status::Error(kInvalidArg, "prov is null");
  TileProvenance p;
  std::error_code ec;
  const fs::path abs = fs::absolute(pbf_path, ec);
  p.source = ec ? pbf_path : abs.lexically_normal().string();
  Status s = StatSourceFile(pbf_path, &p.source_size, &p.source_mtime);
  if (!s.ok()) return s;
  uint64_t h = 0;
  s = XxHash64File(pbf_path, &h);
  if (!s.ok()) return s;
  p.source_hash = XxHash64Hex(h);
  p.profile = profile;
  p.config = config;
  *prov = std::move(p);
  return Status::Ok();
}

Status ReadTileProvenance(const std::string& mbtiles_path, TileProvenance* prov, bool* has) {
  if (prov == nullptr || has == nullptr) return Status::Error(kInvalidArg, "null output");
  detail::SqliteDb db;
  Status s = db.OpenReadOnly(mbtiles_path);
  if (!s.ok()) return s;
  detail::SqliteStmt q;
  s = q.Prepare(db, "SELECT value FROM metadata WHERE name=?");
  if (!s.ok()) return s;
  FillProvenance(
      [&q](const char* key, std::string* value) {
        q.Reset();
        q.BindText(1, key);
        Status st;
        if (!q.Step(&st)) return false;
        *value = q.ColText(0);
        return true;
      },
      prov, has);
  return Status::Ok();
}

Status ReadTileProvenance(const MbtilesFile& mbtiles, TileProvenance* prov, bool* has) {
  if (prov == nullptr || has == nullptr) return Status::Error(kInvalidArg, "null output");
  if (!mbtiles.IsOpen()) return Status::Error(kInvalidArg, "tile set not open");
  FillProvenance(
      [&mbtiles](const char* key, std::string* value) {
        const std::string* v = mbtiles.Metadata(key);
        if (v == nullptr) return false;
        *value = *v;
        return true;
      },
      prov, has);
  return Status::Ok();
}

Status WriteTileProvenance(const std::string& mbtiles_path, const TileProvenance& prov) {
  return WriteMetadataRows(mbtiles_path, {{kSource, prov.source},
                                          {kSize, std::to_string(prov.source_size)},
                                          {kMtime, std::to_string(prov.source_mtime)},
                                          {kHash, prov.source_hash},
                                          {kProfile, prov.profile},
                                          {kConfig, prov.config}});
}

const char* TileStatusName(TileStatus status) {
  switch (status) {
    case TileStatus::kMissing: return "missing";
    case TileStatus::kStale: return "stale";
    case TileStatus::kCurrent: return "current";
  }
  return "missing";
}

Status CheckTileStatus(const std::string& pbf_path, const std::string& mbtiles_path,
                       TileCheck* out, const std::string& known_hash) {
  if (out == nullptr) return Status::Error(kInvalidArg, "out is null");
  *out = TileCheck();
  std::error_code ec;
  if (mbtiles_path.empty() || !fs::is_regular_file(mbtiles_path, ec)) {
    out->status = TileStatus::kMissing;
    return Status::Ok();
  }
  bool has = false;
  Status s = ReadTileProvenance(mbtiles_path, &out->recorded, &has);
  if (!s.ok()) return s;
  if (!has) return Status::Error(kInvalidArg, mbtiles_path + " is hand-built (no provenance)");

  int64_t size = 0, mtime = 0;
  s = StatSourceFile(pbf_path, &size, &mtime);
  if (!s.ok()) return s;
  if (size == out->recorded.source_size && mtime == out->recorded.source_mtime) {
    out->status = TileStatus::kCurrent;
    return Status::Ok();
  }

  std::string hash = known_hash;
  if (hash.empty()) {
    uint64_t h = 0;
    s = XxHash64File(pbf_path, &h);
    if (!s.ok()) return s;
    hash = XxHash64Hex(h);
    out->hashed = true;
  }
  if (hash != out->recorded.source_hash) {
    out->status = TileStatus::kStale;
    return Status::Ok();
  }
  out->status = TileStatus::kCurrent;
  // A read-only tile set stays as it is; the next check hashes again.
  out->rewrote = WriteMetadataRows(mbtiles_path, {{kSize, std::to_string(size)},
                                                  {kMtime, std::to_string(mtime)}})
                     .ok();
  return Status::Ok();
}

}  // namespace fv
