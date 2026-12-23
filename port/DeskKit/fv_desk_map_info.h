// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_desk_map_info.h — the Map Info sheet: what the base map has at one point.
///
/// The right-click menu's Get Info section shows it in the Get Info window,
/// named after the selected map type. The design is in port/map-info-plan.md.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "fv_desk_vector_map.h"  // TileZoom
#include "fvkit/app/capabilities.h"  // ItemInfoSheet
#include "fvkit/catalog/catalog.h"   // CoverageRow
#include "fvkit/formats/frame_metadata.h"
#include "fvkit/geo.h"
#include "fvkit/vector/vector.h"  // FeatureDescription

namespace fv {
namespace desk {

/// Most features one Map Info sheet lists.
constexpr size_t kMapInfoMaxFeatures = 40;

/// Base-map pick tolerance for Map Info, in points.
constexpr double kMapInfoTolerancePt = 4.0;

/// How far from the point the road network's sheet looks for a road, in points.
constexpr double kMapInfoRoadTolerancePt = 12.0;

/// Most map frames one Map Info sheet lists.
constexpr size_t kMapInfoMaxFrames = 8;

/// A catalogued frame under the point and what its own file says about itself.
struct MapInfoFrame {
  CoverageRow row;
  std::string series_label;  ///< the series' display name, else its key
  std::vector<FrameMetadataRow> metadata;
  std::string metadata_error;  ///< why the file's metadata could not be read
};

/// What the sheet is built from; every part is optional.
struct MapInfoInputs {
  std::optional<GeoPoint> position;
  std::string product;     ///< "osm kiawah": the drawn product's format and series
  double scale_denom = 0;  ///< the display scale; 0 = not shown
  std::optional<TileZoom> tile_zoom;
  std::vector<FeatureDescription> features;  ///< topmost first
  bool has_catalog = false;          ///< the product has a catalog: show "Frames here"
  std::vector<MapInfoFrame> frames;  ///< catalogued frames under the point
};

/// A Location section, one section per feature in the order given, then one
/// section per map frame. Titled with the topmost feature's name, else "Map".
app::ItemInfoSheet MapInfoSheet(const MapInfoInputs& in);

/// The section heading for the `index`th feature (0-based): "2. Kiawah Island
/// Parkway (road)". Numbered so two features of the same name stay apart.
std::string MapInfoFeatureHeading(size_t index, const FeatureDescription& d);

/// The section heading for the `index`th frame (0-based) of `count`:
/// "Map frame: n30.dt1", or "Map frame 2: n31.dt1" when there are several.
std::string MapInfoFrameHeading(size_t index, size_t count, const CoverageRow& row);

/// A byte count for people: "812 bytes", "1.4 KB", "23.0 MB" (1 KB = 1024 bytes).
std::string FormatByteSize(int64_t bytes);

}  // namespace desk
}  // namespace fv
