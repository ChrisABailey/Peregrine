// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_job.h — the `.ppjob` model: everything needed to build one Pippin
 * data pack (area of interest, source files, pippin.ini overrides).
 *
 * A job is JSON. Relative paths in it resolve against the job file's
 * directory, so a tracked job can name files elsewhere in the repo.
 * Format reference: port/pack-builder-plan.md (PB-D9).
 */
#ifndef FV_PACK_JOB_H_
#define FV_PACK_JOB_H_

#include <map>
#include <string>
#include <vector>

#include "fv_route_rules.h"
#include "fvkit/geo.h"

namespace fv {
namespace pack {

/** An area of interest in degrees, in MBTiles' west,south,east,north order. */
struct PackBounds {
  double west = 0.0;
  double south = 0.0;
  double east = 0.0;
  double north = 0.0;

  /** True when west < east and south < north, all within the globe. */
  bool Valid() const;
  GeoRect ToGeoRect() const { return GeoRect{{south, west}, {north, east}}; }
  GeoPoint Center() const { return GeoPoint{(south + north) / 2.0, (west + east) / 2.0}; }
  /** "w,s,e,n" with six decimals, the form pippin.ini and MBTiles metadata use. */
  std::string ToString() const;
};

/** Parses "w,s,e,n". kInvalidArg for anything else or an invalid box. */
Status ParseBounds(const std::string& text, PackBounds* out);

/** One source of points for the pack's `.fvpoints`. */
struct PointSource {
  std::string path;   ///< .gpkg, .geojson/.json or .fvpoints
  std::string layer;  ///< GeoPackage table; empty = every feature table
  /// Pack point field -> source field, overriding the by-name match
  /// (keys: name, phone, url, remarks, category).
  std::map<std::string, std::string> fields;
};

/** A read-only feature layer clipped into the pack's `layers/` folder (PB-D14). */
struct LayerSource {
  std::string path;   ///< .gpkg, or .geojson/.json
  std::string table;  ///< GeoPackage table; empty = every feature table, each its own layer
  /// Display name; empty = the source's gpkg_contents identifier, else the table or file name.
  std::string name;
  bool visible = true;  ///< on when the pack is first opened
  /// A style.json written into the layer in place of the source's stored
  /// style; empty keeps the stored one. Set by the builder from the open
  /// overlay at build time; never read from or written to a `.ppjob`.
  std::string style_json;
};

/** Where a job's tiles and roads come from (PB-D21). */
enum class SourcesMode {
  kManual,   ///< `tiles_source` and `graph_sources` as named in the job
  kCatalog,  ///< resolved from the map catalog's `.osm.pbf` extracts (fv_pack_sources.h)
};

/** A file copied into the pack as is. */
struct ExtraFile {
  std::string src;
  std::string dst;  ///< pack-relative
};

struct PackJob {
  int format = 1;
  std::string name;  ///< display name, e.g. "Kiawah Island"
  std::string id;    ///< stable pack id; empty = derived from `name`
  PackBounds bounds;

  /// Catalog mode fills `tiles_source` and `graph_sources` from one extract.
  /// A job without a `sources` entry is manual.
  SourcesMode sources_mode = SourcesMode::kManual;
  /// Catalog mode: the area the tiles and roads were resolved for; not valid when unresolved.
  PackBounds sources_bounds;

  /// Tiles: an `.mbtiles` pyramid cut over `bounds` (PB-D2), or an
  /// `.osm.pbf`/`.osm` extract tilemaker builds them from, then cut the same way.
  std::string tiles_source;
  int tiles_min_zoom = -1;  ///< -1 = the source's own range
  int tiles_max_zoom = -1;

  /// Road graph: one built `.fvroad` copied as is, or `.osm.pbf`/`.osm`
  /// extracts the graph is built from over `bounds`.
  std::vector<std::string> graph_sources;
  bool graph_beach = false;  ///< the graph carries beach arcs; keeps [beach]
  /// DTED trees and lidar GeoTIFF folders a built graph takes heights from.
  std::vector<std::string> elevation;
  /// False builds the graph without heights; `elevation` is kept but not read.
  bool include_elevation = true;

  /** True when the graph is built from OSM rather than copied. */
  bool BuildsGraph() const;
  /** True when the tiles are built by tilemaker from an `.osm.pbf`/`.osm` rather than cut. */
  bool TilesFromOsm() const;

  std::vector<PointSource> points;
  std::string palette_dir;                 ///< PNG icons embedded as the points palette
  std::vector<std::string> palette_icons;  ///< file stems; empty = the default set

  std::string style_light;
  std::string style_dark;
  std::string rules;  ///< routing cost rules; empty uses the default
  /// Per-profile overrides applied to `rules` for the pack's
  /// bike-weights.json; empty copies `rules` as is. Set by the builder from
  /// Peregrine's route key at build time; never written to or read from a `.ppjob`.
  std::map<std::string, routing::ProfileOverrides> rule_adjustments;
  std::string tides;  ///< optional NOAA table; keeps [tides]
  /// Fetch the tide table from NOAA at build time; `tides` is then ignored but kept.
  bool tides_noaa = false;
  std::string tides_station;  ///< NOAA station id; empty = the nearest to the area's centre
  std::string font;   ///< label face; its licence is copied if beside it
  std::string font_licence;

  std::string ini_template;                   ///< pippin.ini to start from
  std::map<std::string, std::string> ini_set;  ///< dotted key -> literal text after '='
  std::vector<std::string> ini_drop;          ///< sections or dotted keys

  std::vector<ExtraFile> extras;
  std::vector<LayerSource> layers;

  /** The pack id, derived from `name` when `id` is empty. */
  std::string PackId() const;
  /** A lower-case file stem from the name ("Kiawah Island" -> "kiawah-island"). */
  std::string FileStem() const;
};

/**
 * A lower-case file stem from a display name: letters and digits kept, every
 * other run of characters one '-'. `fallback` when nothing is left.
 */
std::string SafeFileStem(const std::string& name, const std::string& fallback);

/** Parses a job; relative paths resolve against `base_dir`. */
Status ParsePackJob(const std::string& json, const std::string& base_dir, PackJob* out);
/** Reads a job file. */
Status ReadPackJob(const std::string& path, PackJob* out);
/** Writes a job as JSON with absolute paths. */
Status WritePackJob(const PackJob& job, const std::string& path);
/** The job as JSON text. */
std::string PackJobToJson(const PackJob& job);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_JOB_H_
