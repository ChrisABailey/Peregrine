// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_mbtiles_cut.h — copies the tiles of an MBTiles pyramid that
 * intersect a box into a new file, byte for byte.
 *
 * Same selection and metadata rewrite as port/tools/mbtiles_cut.py: every
 * zoom in the source is kept unless narrowed, `bounds` becomes the box,
 * `center`, `minzoom` and `maxzoom` follow the tiles kept, and the rest of the
 * metadata (including the `json` layer manifest) is carried over.
 */
#ifndef FV_PACK_MBTILES_CUT_H_
#define FV_PACK_MBTILES_CUT_H_

#include <cstdint>
#include <functional>
#include <string>

#include "fv_pack_job.h"

namespace fv {
namespace pack {

struct TileRange {
  int x0 = 0, x1 = 0;  ///< inclusive columns
  int y0 = 0, y1 = 0;  ///< inclusive TMS rows (counted from the south)
};

/** The tiles at zoom `z` that intersect `b`, in MBTiles' TMS row order. */
TileRange TilesCovering(const PackBounds& b, int z);

struct MbtilesCutOptions {
  int min_zoom = -1;  ///< -1 = the source's lowest
  int max_zoom = -1;  ///< -1 = the source's highest
  std::string name;   ///< metadata `name`; empty keeps the source's
};

struct MbtilesCutResult {
  int64_t tiles = 0;
  int min_zoom = -1;
  int max_zoom = -1;
};

/**
 * Writes `dst` (replacing it) with the tiles of `src` intersecting `bounds`.
 * `progress` gets a fraction in [0, 1] per zoom and may return false to
 * cancel (kInterrupted, `dst` removed). kNotFound for a missing source,
 * kInvalidArg when the box selects no tiles.
 */
Status CutMbtiles(const std::string& src, const std::string& dst, const PackBounds& bounds,
                  const MbtilesCutOptions& options, MbtilesCutResult* result,
                  const std::function<bool(double)>& progress = nullptr);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_MBTILES_CUT_H_
