// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_sources.h — a pack's tiles and roads taken from the map catalog
 * (port/pack-builder-plan.md, PB-D21).
 *
 * The smallest catalogued `.osm.pbf` whose coverage contains the whole area
 * is chosen, one with data out to every edge of it before one without; its derived `.mbtiles` is cut for the tiles and the same pbf is
 * clipped for the road graph, so both come from one extract.
 */
#ifndef FV_PACK_SOURCES_H_
#define FV_PACK_SOURCES_H_

#include <string>
#include <vector>

#include "fv_pack_job.h"
#include "fvkit/geo.h"

namespace fv {

class Catalog;

namespace pack {

/** One catalogued OSM extract: a pbf, what it covers and its derived tile set. */
struct OsmExtract {
  std::string pbf;          ///< CoverageRow::source_path
  std::string tiles;        ///< CoverageRow::path: the derived `.mbtiles`, or where a build writes it
  GeoRect bounds;           ///< the pbf's coverage
  std::string tile_status;  ///< "missing", "stale" or "current"
};

/** The catalog's OSM rows that come from a pbf, one per pbf, sorted by pbf path. */
Status CatalogOsmExtracts(const Catalog& catalog, std::vector<OsmExtract>* out);

/** The outcome of resolving a pack's sources from the catalog. */
enum class SourceResult {
  kNoArea,        ///< the job has no valid area; nothing resolved
  kOk,            ///< an extract contains the area and its tiles are current
  kNoExtracts,    ///< the catalog holds no `.osm.pbf` at all
  kNoCover,       ///< no extract touches the area
  kPartialCover,  ///< extracts overlap the area but none contains it
  kTilesMissing,  ///< the chosen extract's tiles are not built
  kTilesStale,    ///< the chosen extract's tiles were built from other bytes
};

/** Which extract the pack's tiles and roads come from, or why none. */
struct SourceResolution {
  SourceResult result = SourceResult::kNoArea;
  std::string pbf;    ///< the chosen extract; empty unless an extract contains the area
  std::string tiles;  ///< its derived `.mbtiles` (current, stale, or the path a build writes)
  /// kPartialCover: the overlapping pbfs, most overlap first.
  std::vector<std::string> overlapping;
  /// True when a catalog-mode job's paths were kept rather than chosen again.
  bool kept = false;
  /// Set when `pbf` has little or no data along some edge of the area and no
  /// better extract is catalogued; one line for the user naming the edges.
  std::string warning;
  /// One line for the user: the shortfall, or "" for kOk and kNoArea.
  std::string message;

  /** True when the chosen extract's tiles need building before the pack can be. */
  bool NeedsTileBuild() const {
    return result == SourceResult::kTilesMissing || result == SourceResult::kTilesStale;
  }
};

/**
 * Chooses the extract for `area`: of those whose coverage contains it, one
 * whose data also reaches every edge (`PbfDataBounds`), then the one with the
 * smallest coverage, then the smaller pbf file, then the path. A pbf without a
 * header bbox is read once per process to find where its data ends; one that
 * cannot be read is taken at its catalogued coverage.
 */
SourceResolution ResolveOsmSources(const std::vector<OsmExtract>& extracts, const PackBounds& area);

/**
 * Fills a catalog-mode job's tiles and roads from `extracts` and marks the job
 * catalog mode. Paths already in the job are kept when they were resolved for
 * its current area and both files exist, unless the pbf's data stops short of
 * the area and another extract's does not; otherwise the job is resolved again,
 * and when no extract contains the area its tiles and roads are cleared. A
 * tile set the catalog lists but that is no longer on disk reads missing.
 */
SourceResolution ApplyCatalogSources(const std::vector<OsmExtract>& extracts, PackJob* job);

/**
 * For a catalog-mode job, checks that its tile set still matches its pbf
 * (`CheckTileStatus`: cheap when size and mtime match, else one hash), so the
 * tiles and the graph come from the same bytes. Ok for a manual job.
 */
Status CheckCatalogSources(const PackJob& job);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_SOURCES_H_
