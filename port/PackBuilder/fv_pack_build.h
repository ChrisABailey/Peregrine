// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_build.h — builds a Pippin data pack directory from a PackJob.
 * Layout and pippin.ini rules: port/pack-builder-plan.md (PB-D5, PB-D7).
 */
#ifndef FV_PACK_BUILD_H_
#define FV_PACK_BUILD_H_

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "fv_pack_graph.h"
#include "fv_pack_job.h"
#include "fv_pack_layers.h"
#include "fv_pack_mbtiles_cut.h"
#include "fv_pack_points.h"
#include "fv_pack_tides.h"

namespace fv {
namespace pack {

/**
 * Files a job may leave unnamed; the host supplies them (repo paths for the CLI,
 * bundle paths in an app). An empty style or rules field in a job means these.
 */
struct PackDefaults {
  std::string ini_template;
  std::string ini_schema;  ///< pippin-ini.schema.json, for the settings editor
  std::string rules;        ///< bike-weights-city.json
  std::string style_light;  ///< osm-styles/osm-bike-style.json
  std::string style_dark;   ///< osm-styles/osm-bike-style-dark.json
  std::string font;
  std::string font_licence;
  std::string palette_dir;
  std::string tilemaker_config;   ///< config-peregrine.json, for tiles from .osm.pbf
  std::string tilemaker_process;  ///< process-peregrine.lua
};

/** Progress: a fraction in [0, 1] and what is happening; return false to cancel. */
using PackProgress = std::function<bool(double fraction, const std::string& step)>;

struct PackBuildOptions {
  bool zip = false;          ///< also write `<out_dir>.pippinpack` beside the directory
  std::string builder = "fvpackbuild 1";
  /// Tiles from .osm.pbf: the tilemaker binary ("" = $FV_TILEMAKER, then PATH) and
  /// the directory it runs in, which holds the shapefiles its config names
  /// ("" = $FV_TILEMAKER_DIR, then the binary's directory). Machine settings, not job fields.
  std::string tilemaker;
  std::string tilemaker_dir;
  /// A job with `tides_noaa`: the transport, the tide cache directory and the clock.
  NoaaTideOptions tides;
};

struct PackReport {
  std::string pack_dir;
  std::string zip_path;  ///< empty unless zipped
  MbtilesCutResult tiles;
  PackGraphReport graph;  ///< for a copied graph only nodes, arcs and has_elevation
  PointsReport points;
  std::vector<LayerReport> layers;    ///< one per layer file, in job order
  std::string tide_station;  ///< the NOAA station id fetched; empty for a file or no tides
  std::vector<std::string> files;    ///< pack-relative, as listed in pack.json
  std::vector<std::string> problems;  ///< from ValidatePack; empty on success
};

/**
 * The pippin.ini values a pack takes from its job rather than from the template
 * (initial search text, wind point at the area's centre), as literals. The job's
 * own `ini_set` overrides them.
 */
std::map<std::string, std::string> JobDerivedIniValues(const PackJob& job);

/**
 * Builds the pack into `out_dir`. The pack is assembled beside it in
 * `<out_dir>.partial` and moved into place only when complete and valid; an
 * existing `out_dir` is replaced only if it is a pack (holds pack.json) or is
 * empty, else kInvalidArg. kInterrupted when `progress` cancels.
 */
Status BuildPack(const PackJob& job, const PackDefaults& defaults, const std::string& out_dir,
                 const PackBuildOptions& options, PackReport* report,
                 const PackProgress& progress = nullptr);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_BUILD_H_
