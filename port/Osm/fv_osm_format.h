// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv::OsmFrameEnumerator — OSM vector data as catalog rows, the analog of
 * EncFrameEnumerator. It lives in fv_osm, not fvkit/formats, because fv_osm
 * links fv_fvkit. RegisterOsmFormat() is called beside RegisterBuiltinFormats().
 *
 * A vector `.mbtiles` is one row and one series, keyed by the file stem
 * ("us-south"), not the tileset's `name` metadata: the key is a stable,
 * space-free handle (`--series osm/us-south`).
 *
 * An `.osm.pbf` is also one row, keyed by its name minus `.osm.pbf`. Its
 * coverage is the pbf's (header bbox, else one full read); its `path` is the
 * drawable `.mbtiles` derived from it, found by provenance (fv_osm_provenance.h)
 * among the scanned files and the tile cache folder, or when there is none the
 * path a build would write. `tile_status` says missing, stale or current
 * (stale also when its profile or config differs, SetOsmTileProfileNames). A
 * derived `.mbtiles` that matches a scanned pbf is folded into the pbf's row.
 *
 * Scale is 0: a pyramid is a scale range, not a compilation scale, so the
 * catalog fits its bounds instead of jumping to a nominal scale and keeps it
 * off the PageUp/PageDown ladder.
 */

#ifndef FV_OSM_FORMAT_H_
#define FV_OSM_FORMAT_H_

#include <string>
#include <vector>

#include "fvkit/formats/enumerate.h"
#include "fvkit/formats/frame_metadata.h"

namespace fv {

class OsmFrameEnumerator : public IFrameEnumerator {
 public:
  OsmFrameEnumerator() = default;

  /// Scans `dir` for `.mbtiles` and `.osm.pbf` files; `dir` may also be one
  /// such file. A raster `.mbtiles` is skipped, not an error; `.partial` files
  /// are ignored.
  Status Begin(const std::string& dir) override;
  bool Next(FrameInfo* info) override;

  /// Raster pyramids skipped, and files that would not open at all.
  /// Diagnostics for a scan log, not errors.
  size_t skipped_raster() const { return skipped_raster_; }
  size_t skipped_unreadable() const { return skipped_unreadable_; }
  /// How many pbfs took their bounds from the header and from a full read,
  /// and how many were hashed during the last Begin.
  size_t pbf_header_bounds() const { return pbf_header_bounds_; }
  size_t pbf_full_reads() const { return pbf_full_reads_; }
  size_t pbf_hashes() const { return pbf_hashes_; }

 private:
  std::vector<FrameInfo> frames_;  // sorted by path
  size_t next_ = 0;
  size_t skipped_raster_ = 0;
  size_t skipped_unreadable_ = 0;
  size_t pbf_header_bounds_ = 0;
  size_t pbf_full_reads_ = 0;
  size_t pbf_hashes_ = 0;
};

/// Sets the folder where tile sets derived from pbfs go when the pbf's own
/// folder is not writable or its name is taken; scans also look there for
/// derived tile sets. Empty means no cache folder. Process-wide, thread-safe.
void SetOsmTileCacheDir(const std::string& dir);
std::string OsmTileCacheDir();

/// The tilemaker Lua profile and config file names derived tile sets are
/// expected to record (`fv_profile`, `fv_config`). A derived set whose
/// recorded name differs is stale; an empty expected name is not compared.
/// A set recorded with no `fv_config` counts as `default_config`.
/// Hand-built sets are never compared. Process-wide, thread-safe.
struct OsmTileProfileNames {
  std::string profile;
  std::string config;
  std::string default_config;
};
void SetOsmTileProfileNames(const OsmTileProfileNames& names);
OsmTileProfileNames GetOsmTileProfileNames();

/// Registers "osm", enumerator only: OSM is drawn through OsmVectorSource and
/// has no raster or elevation surface, like "vpf" and "enc". Idempotent.
/// The `metadata` table of a vector .mbtiles for display: TileJSON keys,
/// the fv_* provenance rows and the vector layer names. `describe_frame` of "osm".
Status DescribeOsmFrame(const std::string& path, std::vector<FrameMetadataRow>* out);

void RegisterOsmFormat();

}  // namespace fv

#endif  // FV_OSM_FORMAT_H_
