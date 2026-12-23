// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_desk_osm_tiles.h — building the `.mbtiles` of catalogued `.osm.pbf`
/// files in the background (port/pack-builder-plan.md, PB-D17, PB-D18).
///
/// `OsmTileTasks` lists the OSM rows whose tiles are missing or stale;
/// `OsmTileBuild` runs tilemaker for each on its own thread, records the
/// provenance rows, moves the result into place through `<final>.partial`,
/// and rescans the row's data source so the row reads `current`.
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "fv_pack_build.h"
#include "fv_pack_tilemaker.h"
#include "fvkit/geo.h"

namespace fv {

class Catalog;

namespace desk {

/// One tile set to build: an OSM coverage row that is missing or stale.
struct OsmTileTask {
  std::string name;    ///< the row's series key ("kiawah")
  std::string pbf;     ///< CoverageRow::source_path
  std::string path;    ///< CoverageRow::path: the existing or expected `.mbtiles`; may be empty
  std::string status;  ///< "missing" or "stale"
  GeoRect bounds;      ///< the pbf's coverage
};

/// The catalog's OSM rows with tile status missing or stale, sorted by pbf path.
Status OsmTileTasks(const Catalog& catalog, std::vector<OsmTileTask>* out);

/// The tilemaker invocation every OSM tile build uses: `tilemaker` and
/// `tilemaker_dir` from the user settings (`osm_tiles.tilemaker`,
/// `osm_tiles.tilemaker_dir`; "" for the fallbacks), config and Lua
/// profile from the pack defaults. The one place that decides them.
pack::TilemakerRun OsmTileBuildRun(const std::string& tilemaker, const std::string& tilemaker_dir,
                                   const pack::PackDefaults& defaults);
/// As above with the Lua profile and config the user chose (`osm_tiles.profile`,
/// `osm_tiles.config`); an empty one falls back to the pack defaults' file.
pack::TilemakerRun OsmTileBuildRun(const std::string& tilemaker, const std::string& tilemaker_dir,
                                   const std::string& profile, const std::string& config,
                                   const pack::PackDefaults& defaults);

/// A snapshot of a running or finished tile build.
struct OsmTileProgress {
  int done = 0;          ///< tile sets finished, built or not
  int total = 0;
  std::string current;   ///< the name of the set being built; "" between sets
  int landed = 0;        ///< tile sets built and catalogued
  bool finished = false;
  bool cancelled = false;
};

class OsmTileBuild {
 public:
  /// Starts building `tasks` with `run` (its `scratch_dir` is ignored; each
  /// set gets its own). The catalog at `catalog_path` (a file) is rescanned
  /// on its own connection after each set lands. Output goes to the task's
  /// `path` when its folder is writable and the name is free or holds a
  /// derived set, else to `cache_dir/<name>.mbtiles`.
  OsmTileBuild(std::string catalog_path, std::vector<OsmTileTask> tasks, pack::TilemakerRun run,
               std::string cache_dir);
  /// Cancels and joins.
  ~OsmTileBuild();
  OsmTileBuild(const OsmTileBuild&) = delete;
  OsmTileBuild& operator=(const OsmTileBuild&) = delete;

  OsmTileProgress Progress() const;
  /// Stops tilemaker; the set in progress leaves no `.mbtiles` or `.partial`.
  void Cancel();
  /// Blocks until the worker has finished.
  void Wait();

  /// The `.mbtiles` written, in task order. Valid once finished.
  std::vector<std::string> Built() const;
  /// One line per set not built, naming it and why. Valid once finished.
  std::vector<std::string> Errors() const;
  /// What the build did, for the user. Valid once finished.
  std::string Summary() const;

 private:
  void Run();
  /// Builds one set; Ok with `*out` set, or why not.
  Status BuildOne(const OsmTileTask& task, std::string* out);
  /// Where `task`'s tiles go; "" with `*why` when nowhere.
  std::string ChooseOutput(const OsmTileTask& task, std::string* why) const;

  const std::string catalog_path_;
  const std::vector<OsmTileTask> tasks_;
  const pack::TilemakerRun run_;
  const std::string cache_dir_;
  std::atomic<bool> cancel_{false};

  mutable std::mutex mu_;
  OsmTileProgress progress_;
  std::vector<std::string> built_;
  std::vector<std::string> errors_;

  std::thread worker_;
};

}  // namespace desk
}  // namespace fv
