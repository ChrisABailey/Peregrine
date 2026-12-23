// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_osm_pbf_header.h — coverage of an `.osm.pbf` extract for the catalog:
 * the HeaderBlock bounding box when the file declares one, else the bounds of
 * its nodes from one full read.
 */

#ifndef FV_OSM_PBF_HEADER_H_
#define FV_OSM_PBF_HEADER_H_

#include <string>

#include "fvkit/geo.h"

namespace fv {

/// Reads only the first blob (the "OSMHeader" one) and decodes
/// HeaderBlock.bbox. `*has_bbox` is false when the header carries none; that
/// is not an error. kIoError for a file that is not an OSM PBF.
Status ReadPbfHeaderBounds(const std::string& path, GeoRect* bounds, bool* has_bbox);

/// Where PbfBounds got its answer.
enum class PbfBoundsSource { kHeader, kFullRead };

/// The header bbox, or when there is none the bounds of every node in the
/// file (one full read). kNotFound when the file holds no nodes at all.
Status PbfBounds(const std::string& path, GeoRect* bounds, PbfBoundsSource* source);

/// The area the file has data for: the header bbox, or when there is none the
/// node bounds without the outermost 0.1% of nodes on each side (one full
/// read). A cut without a header bbox keeps whole ways that cross its edge,
/// and a few long ones can put PbfBounds far outside the cut. Open sea at an
/// edge holds few nodes too, so an undeclared area can also come out short.
Status PbfDataBounds(const std::string& path, GeoRect* bounds, PbfBoundsSource* source);

}  // namespace fv

#endif  // FV_OSM_PBF_HEADER_H_
