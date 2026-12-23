// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_osm_provenance.h — where a derived `.mbtiles` came from, recorded in its
 * own metadata table, and whether it still matches its `.osm.pbf`.
 *
 * Rows: fv_source (pbf absolute path), fv_source_size (bytes),
 * fv_source_mtime (whole seconds since the Unix epoch), fv_source_hash
 * (XXH64, 16 hex digits), fv_profile (tilemaker Lua file name), fv_config
 * (tilemaker config file name). A file without fv_source is hand-built.
 */

#ifndef FV_OSM_PROVENANCE_H_
#define FV_OSM_PROVENANCE_H_

#include <cstdint>
#include <string>

#include "fvkit/geo.h"

namespace fv {

class MbtilesFile;

/// The provenance rows of a derived tile set.
struct TileProvenance {
  std::string source;       ///< fv_source: the pbf's absolute path
  int64_t source_size = 0;  ///< fv_source_size, bytes
  int64_t source_mtime = 0; ///< fv_source_mtime, seconds since the epoch
  std::string source_hash;  ///< fv_source_hash, 16 lowercase hex digits
  std::string profile;      ///< fv_profile, Lua file name
  std::string config;       ///< fv_config, config file name
};

/// Size in bytes and modification time in whole seconds since the epoch.
Status StatSourceFile(const std::string& path, int64_t* size, int64_t* mtime);

/// Fills `prov` from `pbf_path`: absolute path, size, mtime and hash (reads
/// the whole file). `profile` and `config` are stored as given.
Status MakeTileProvenance(const std::string& pbf_path, const std::string& profile,
                          const std::string& config, TileProvenance* prov);

/// Reads the provenance rows. `*has` is false (and the call succeeds) for a
/// hand-built file with no fv_source row.
Status ReadTileProvenance(const std::string& mbtiles_path, TileProvenance* prov, bool* has);
/// As above, from a file that is already open.
Status ReadTileProvenance(const MbtilesFile& mbtiles, TileProvenance* prov, bool* has);

/// Writes or replaces all six provenance rows; other metadata is untouched.
Status WriteTileProvenance(const std::string& mbtiles_path, const TileProvenance& prov);

/// Whether a derived tile set exists and matches its source.
enum class TileStatus { kMissing, kStale, kCurrent };

/// "missing", "stale" or "current".
const char* TileStatusName(TileStatus status);

/// The outcome of CheckTileStatus.
struct TileCheck {
  TileStatus status = TileStatus::kMissing;
  /// The rows as recorded before any rewrite, for callers that compare
  /// further fields (profile, config).
  TileProvenance recorded;
  bool hashed = false;    ///< the pbf was hashed
  bool rewrote = false;   ///< size and mtime rows were brought up to date
};

/// Compares a pbf with its derived tile set. No `mbtiles_path` file: missing.
/// Recorded size and mtime equal the pbf's: current, without hashing.
/// Otherwise the pbf is hashed (or `known_hash` used): an equal hash is
/// current and the size and mtime rows are rewritten (skipped silently when
/// the file cannot be written); a different one is stale. kInvalidArg for a
/// tile set with no provenance rows.
Status CheckTileStatus(const std::string& pbf_path, const std::string& mbtiles_path,
                       TileCheck* out, const std::string& known_hash = std::string());

}  // namespace fv

#endif  // FV_OSM_PROVENANCE_H_
