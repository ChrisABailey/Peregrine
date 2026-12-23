// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_road_info.h — Get Info rows for the road-graph arc nearest a point.
#pragma once

#include <string>
#include <vector>

#include "fv_road_graph.h"
#include "fvkit/app/capabilities.h"  // InfoRow

namespace fv {

/// Appends rows under `section` describing the road `snap` found: name, class,
/// length, distance from the query, speed, lanes, surface, access, grade, and
/// each direction of travel the graph stores (one-way, bike provision and
/// route, the junction at its end), then the end nodes with their OSM ids.
void AppendRoadArcRows(const routing::RoadGraph& graph, const routing::RoadGraph::ArcSnap& snap,
                       const std::string& section, std::vector<app::InfoRow>* rows);

}  // namespace fv
