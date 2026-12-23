// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_desk_catalog_build.h — building a map catalog in the background.
///
/// `PlanScan` decides what an auto-detect scan of a directory tries (each
/// known format at the directory and at its conventional subdirectory, plus
/// every VPF database under it); `CatalogBuild` runs a plan on its own thread
/// over its own connection to the catalog file, reporting progress per data
/// source and stopping between sources when cancelled.
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "fvkit/geo.h"

namespace fv {
namespace desk {

/// One data source to try: `format` at the first of `dirs` that yields frames.
struct ScanStep {
  std::string format;
  std::vector<std::string> dirs;
  /// Keep the source registered when its scan finds nothing (a rescan of a
  /// source the user added); otherwise it is removed again.
  bool keep_if_empty = false;
};

/// A format and the subdirectory its data conventionally sits in ("" for none).
struct ScanFormat {
  std::string format;
  std::string subdir;
};

/// The auto-detect table: cadrg/rpf, tiros/tiros3, dted/dted, dted-shaded/dted,
/// geotiff/geotiff, gpkg/gpkg, enc/enc, osm/OSM, lidar/lidar, lidar-shaded/lidar.
/// DTED and lidar each appear twice on purpose: once as elevation, once as
/// the shaded-relief raster.
const std::vector<ScanFormat>& DefaultScanFormats();

/// The folders `PlanScan` looks for, for a message: "rpf, tiros3, dted, …, vpf",
/// each once, in table order.
std::string ScanFolderNames();

/// Directories under `root` holding a VPF database header table (`dht`), at
/// most `max_depth` levels down. Hidden directories are skipped and a
/// database is not searched for nested ones. Sorted.
std::vector<std::string> FindVpfDatabases(const std::string& root, int max_depth = 4);

/// The steps of an auto-detect scan of `root`, in `formats` order, then one
/// "vpf" step per VPF database under its "vpf" folder. Each format scans only
/// its own folder: `root` itself when `root` is named after it, else the child
/// of that name (either ignoring case), so a large data tree is not walked
/// once per format. A format with no registered enumerator, or no folder, is
/// left out.
std::vector<ScanStep> PlanScan(const std::string& root,
                               const std::vector<ScanFormat>& formats = DefaultScanFormats());

/// The catalog meta key holding the directories Generate Coverage scans, one
/// absolute path per line.
inline constexpr char kScanRootsMetaKey[] = "scan_roots";

/// `path` made absolute against the working directory and lexically
/// normalised, without a trailing separator.
std::string AbsolutePath(const std::string& path);

/// True when `path` is `root` or lies under it. Spellings that differ only in
/// case match when both exist and name the same directory.
bool PathWithin(const std::string& path, const std::string& root);

/// True when scanning `root` reads `path`: `path` is `root`, or lies in one of
/// the per-format folders `PlanScan` reads there ("enc", "rpf", …), whether or
/// not that folder exists yet. A folder beside those is not read.
bool ScanReaches(const std::string& root, const std::string& path);

/// The directories to scan for an existing catalog's data sources, given as
/// (path, format): each made absolute, a format's conventional subdirectory
/// ("…/dted" for dted) replaced by its parent, and any path inside another
/// dropped. Sorted.
std::vector<std::string> RootsFromSources(
    const std::vector<std::pair<std::string, std::string>>& path_format);

/// What one step catalogued.
struct ScanResult {
  std::string format;
  std::string path;
  int frames = 0;
};

/// A snapshot of a running or finished build.
struct BuildProgress {
  int done = 0;          ///< steps finished
  int total = 0;         ///< steps planned
  std::string current;   ///< "cadrg  /data/rpf" while scanning; "" between steps
  bool removing = false;  ///< clearing the old coverage before the first step
  bool finished = false;
  bool cancelled = false;
};

/// The catalog meta key holding the base map `PrepareDefaultCatalog` last added.
inline constexpr char kBasemapMetaKey[] = "basemap_dir";

/// Makes the catalog at `path` ready for a first launch: creates it, with its
/// directory, when it does not exist, and catalogues the map data in `basemap`
/// ("" for none, which leaves a new catalog empty). `basemap` is added once,
/// so one the user takes off the list stays off; it is added again, in the old
/// one's place, only when the old one is gone from disk. Scans on the calling
/// thread, so `basemap` is meant to be small.
Status PrepareDefaultCatalog(const std::string& path, const std::string& basemap);

class CatalogBuild {
 public:
  /// Starts running `steps` against the catalog database at `catalog_path`
  /// (a file; a second connection cannot see a ":memory:" database). With
  /// `replace_existing`, every data source and its coverage is removed first.
  CatalogBuild(std::string catalog_path, std::vector<ScanStep> steps,
               bool replace_existing = false);
  /// Cancels and joins.
  ~CatalogBuild();
  CatalogBuild(const CatalogBuild&) = delete;
  CatalogBuild& operator=(const CatalogBuild&) = delete;

  BuildProgress Progress() const;
  /// Stops after the step in progress; a source's scan is not interrupted.
  void Cancel();
  /// Blocks until the worker has finished.
  void Wait();

  /// Valid once `Progress().finished`.
  std::vector<ScanResult> Results() const;
  std::vector<std::string> Errors() const;
  /// One line for the user: frames and sources catalogued, or why none were.
  std::string Summary() const;

 private:
  void Run();

  const std::string catalog_path_;
  const std::vector<ScanStep> steps_;
  const bool replace_existing_;
  std::atomic<bool> cancel_{false};

  mutable std::mutex mu_;
  BuildProgress progress_;
  std::vector<ScanResult> results_;
  std::vector<std::string> errors_;

  std::thread worker_;
};

}  // namespace desk
}  // namespace fv
