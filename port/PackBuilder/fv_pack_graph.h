// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_graph.h — a pack's road graph built from raw OSM over the area of
 * interest, with heights from every elevation source that covers it.
 * Rules: port/pack-builder-plan.md (PB-D8, PB-D12).
 */
#ifndef FV_PACK_GRAPH_H_
#define FV_PACK_GRAPH_H_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "fv_pack_job.h"
#include "fv_road_graph.h"

namespace fv {
namespace pack {

/** What the builder needs to make a graph; the PackJob's graph section. */
struct PackGraphSpec {
  std::vector<std::string> osm;        ///< .osm.pbf / .osm inputs, merged
  PackBounds bounds;                   ///< ways touching it are kept whole
  bool beach = false;                  ///< synthesise beach arcs (`fvgraph --beach`)
  bool honor_access = true;
  std::vector<std::string> elevation;  ///< DTED trees and lidar GeoTIFF folders
};

/** One elevation source as the builder used it. */
struct ElevationSourceReport {
  std::string dir;
  bool lidar = false;      ///< GeoTIFF folder; false = DTED tree
  bool used = false;       ///< has data and overlaps the area
  int64_t samples = 0;     ///< samples this source answered
  double aoi_covered = 0;  ///< share of the area this source covers, 0..1
};

struct PackGraphReport {
  routing::RoadGraphBuildStats build;
  routing::ElevationStats elevation;
  bool has_elevation = false;
  /// Share of the area with heights from some source, 0..1.
  double aoi_covered = 0.0;
  std::vector<ElevationSourceReport> sources;  ///< lidar first, then DTED, in job order
  uint32_t nodes = 0;
  uint32_t arcs = 0;
  double seconds = 0.0;
};

/** A step name for progress; return false to cancel. */
using GraphProgress = std::function<bool(const std::string& step)>;

/**
 * Builds the graph and writes it to `out_path` (`.fvroad`). Where sources
 * overlap, lidar answers before DTED; DTED goes through the ground filter
 * `fvgraph` uses for a surface model, lidar is read raw. No source over the
 * area builds a graph without heights. kInterrupted when `progress` cancels.
 */
Status BuildPackGraph(const PackGraphSpec& spec, const std::string& out_path,
                      PackGraphReport* report, const GraphProgress& progress = nullptr);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_GRAPH_H_
