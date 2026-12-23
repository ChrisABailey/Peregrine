// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_points.h — builds a pack's `.fvpoints` from the point features of
 * GeoPackage, GeoJSON and `.fvpoints` sources inside the area (PB-D6).
 */
#ifndef FV_PACK_POINTS_H_
#define FV_PACK_POINTS_H_

#include <cstdint>
#include <string>
#include <vector>

#include "fv_pack_job.h"

namespace fv {
namespace pack {

/** Marker width written for feature-layer points, in authored pixels (Pippin's starter size). */
constexpr double kPackMarkerSizePx = 18.0;

/** The icon set embedded when a job names none: Pippin's starter palette. */
const std::vector<std::string>& DefaultPaletteIcons();

struct PointsSourceReport {
  std::string path;
  int64_t written = 0;
  int64_t outside = 0;    ///< point features outside the area
  int64_t not_point = 0;  ///< lines and areas, skipped
};

struct PointsReport {
  int64_t points = 0;
  int64_t symbols = 0;
  std::vector<std::string> missing_icons;  ///< palette names with no PNG
  std::vector<PointsSourceReport> sources;
};

/**
 * Writes `dst` (replacing it) titled `title`. The palette is embedded first;
 * a source field maps to a pack field by `PointSource::fields`, else by name
 * ignoring case; every other field becomes an extra field (PB-D27). A point whose `icon` (else `category`) value names a palette
 * symbol wears that symbol. kNotFound or kInvalidArg name the failing source.
 */
Status BuildPoints(const std::vector<PointSource>& sources, const PackBounds& bounds,
                   const std::string& palette_dir, const std::vector<std::string>& palette_icons,
                   const std::string& title, const std::string& dst, PointsReport* report);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_POINTS_H_
