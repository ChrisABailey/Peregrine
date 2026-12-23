// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_layers.h — a pack's read-only feature layers (PB-D14): each source
 * table clipped to the area into its own `layers/<stem>.gpkg`, and the checks
 * ValidatePack runs on them.
 */
#ifndef FV_PACK_LAYERS_H_
#define FV_PACK_LAYERS_H_

#include <cstdint>
#include <string>
#include <vector>

#include "fv_pack_job.h"
#include "fvkit/feature/geometry.h"

namespace fv {

class Settings;

namespace pack {

/** The pack folder that holds the layer files. */
constexpr const char* kLayersDir = "layers";

/** One layer written into the pack. */
struct LayerReport {
  std::string name;  ///< display name, the output's gpkg_contents identifier
  std::string file;  ///< pack-relative, "layers/<stem>.gpkg"
  std::string source;
  bool visible = true;
  int64_t kept = 0;
  int64_t dropped = 0;  ///< outside the area or without geometry
  bool style_carried = false;  ///< false: the default style was written
};

/**
 * True when `geometry` meets `rect` (edges inclusive). Lines meet it when a
 * segment crosses or lies inside it; areas when the exterior ring crosses it
 * or one holds the other, holes ignored; multi-geometries when any part does.
 * Coordinates are taken as plane lon/lat; `rect` must not cross ±180.
 */
bool GeometryIntersectsRect(const Geometry& geometry, const GeoRect& rect);

/**
 * Writes one GeoPackage per source table into `pack_dir/layers/`, keeping the
 * features whose geometry meets `bounds`, whole, with the source's schema and
 * ids. The style is `LayerSource::style_json` when set, else the source's
 * stored style, else the default style. Stems come from the display names
 * and are unique within the pack. Errors name the failing source file.
 */
Status BuildLayers(const std::vector<LayerSource>& sources, const PackBounds& bounds,
                   const std::string& pack_dir, std::vector<LayerReport>* report);

/** Splits a `layers.files`/`layers.hidden` value into trimmed, non-empty paths. */
std::vector<std::string> SplitLayerList(const std::string& value);

/**
 * Appends a problem for each `layers.files` path that is missing or is not a
 * GeoPackage holding exactly one feature table, and for each `layers.hidden`
 * path that `layers.files` does not list.
 */
void CheckPackLayers(const std::string& pack_dir, const Settings& ini,
                     std::vector<std::string>* problems);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_LAYERS_H_
