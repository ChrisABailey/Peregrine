// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_desk_osm_tiles.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "fv_desk_catalog_build.h"
#include "fv_osm_provenance.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/log.h"

namespace fv {
namespace desk {
namespace {

namespace fs = std::filesystem;

bool DirWritable(const fs::path& dir) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return false;
#ifdef _WIN32
  return _waccess(dir.wstring().c_str(), 2) == 0;
#else
  return access(dir.string().c_str(), W_OK) == 0;
#endif
}

/// True for a tile set carrying provenance rows, which a build may replace.
bool IsDerived(const fs::path& mbtiles) {
  TileProvenance prov;
  bool has = false;
  return ReadTileProvenance(mbtiles.string(), &prov, &has).ok() && has;
}

std::string FileName(const std::string& path) { return fs::path(path).filename().string(); }

}  // namespace

Status OsmTileTasks(const Catalog& catalog, std::vector<OsmTileTask>* out) {
  out->clear();
  std::vector<CoverageRow> rows;
  const Status s = catalog.SelectByGeoRect(GeoRect::World(), &rows);
  if (!s.ok()) return s;
  for (const CoverageRow& r : rows) {
    if (r.format != "osm" || r.source_path.empty()) continue;
    if (r.tile_status != "missing" && r.tile_status != "stale") continue;
    out->push_back(OsmTileTask{r.series_key, r.source_path, r.path, r.tile_status, r.bounds});
  }
  std::sort(out->begin(), out->end(),
            [](const OsmTileTask& a, const OsmTileTask& b) { return a.pbf < b.pbf; });
  return Status::Ok();
}

pack::TilemakerRun OsmTileBuildRun(const std::string& tilemaker, const std::string& tilemaker_dir,
                                   const pack::PackDefaults& defaults) {
  return OsmTileBuildRun(tilemaker, tilemaker_dir, std::string(), std::string(), defaults);
}

pack::TilemakerRun OsmTileBuildRun(const std::string& tilemaker, const std::string& tilemaker_dir,
                                   const std::string& profile, const std::string& config,
                                   const pack::PackDefaults& defaults) {
  pack::TilemakerRun run;
  run.binary = tilemaker;
  run.resources_dir = tilemaker_dir;
  run.config = config.empty() ? defaults.tilemaker_config : config;
  run.process = profile.empty() ? defaults.tilemaker_process : profile;
  return run;
}

OsmTileBuild::OsmTileBuild(std::string catalog_path, std::vector<OsmTileTask> tasks,
                           pack::TilemakerRun run, std::string cache_dir)
    : catalog_path_(std::move(catalog_path)),
      tasks_(std::move(tasks)),
      run_(std::move(run)),
      cache_dir_(std::move(cache_dir)) {
  progress_.total = static_cast<int>(tasks_.size());
  worker_ = std::thread([this] { Run(); });
}

OsmTileBuild::~OsmTileBuild() {
  Cancel();
  if (worker_.joinable()) worker_.join();
}

OsmTileProgress OsmTileBuild::Progress() const {
  std::lock_guard<std::mutex> lock(mu_);
  return progress_;
}

void OsmTileBuild::Cancel() { cancel_ = true; }

void OsmTileBuild::Wait() {
  if (worker_.joinable()) worker_.join();
}

std::vector<std::string> OsmTileBuild::Built() const {
  std::lock_guard<std::mutex> lock(mu_);
  return built_;
}

std::vector<std::string> OsmTileBuild::Errors() const {
  std::lock_guard<std::mutex> lock(mu_);
  return errors_;
}

std::string OsmTileBuild::Summary() const {
  std::lock_guard<std::mutex> lock(mu_);
  std::string text;
  if (built_.empty() && !progress_.cancelled && !errors_.empty()) {
    text = "OSM tiles not built.";
  } else {
    text = "Built OSM tiles for " + std::to_string(built_.size()) + " of " +
           std::to_string(progress_.total) + (progress_.total == 1 ? " set." : " sets.");
  }
  if (progress_.cancelled) text += " Cancelled.";
  for (const std::string& e : errors_) text += "\n" + e;
  return text;
}

std::string OsmTileBuild::ChooseOutput(const OsmTileTask& task, std::string* why) const {
  std::error_code ec;
  if (!task.path.empty()) {
    const fs::path p(task.path);
    // A hand-built file of the same name is never overwritten.
    if (DirWritable(p.parent_path()) && (!fs::exists(p, ec) || IsDerived(p))) return p.string();
  }
  if (cache_dir_.empty()) {
    *why = "no writable folder for its tiles (" +
           (task.path.empty() ? task.pbf : fs::path(task.path).parent_path().string()) +
           " is read-only and there is no tile cache folder)";
    return std::string();
  }
  fs::create_directories(cache_dir_, ec);
  if (!DirWritable(cache_dir_)) {
    *why = "the tile cache folder " + cache_dir_ + " cannot be written";
    return std::string();
  }
  const fs::path p = fs::path(cache_dir_) / (task.name + ".mbtiles");
  if (fs::exists(p, ec) && !IsDerived(p)) {
    *why = "a hand-built " + p.string() + " holds the name";
    return std::string();
  }
  return p.string();
}

Status OsmTileBuild::BuildOne(const OsmTileTask& task, std::string* out) {
  std::string why;
  const std::string final_path = ChooseOutput(task, &why);
  if (final_path.empty()) return Status::Error(kNotFound, why);
  const pack::PackBounds bounds{task.bounds.ll.lon, task.bounds.ll.lat, task.bounds.ur.lon,
                                task.bounds.ur.lat};
  if (!bounds.Valid()) return Status::Error(kInvalidArg, "the pbf's bounds are not a valid box");

  // tilemaker picks its output format from the file extension, so it writes
  // `tiles.mbtiles` in a hidden scratch folder beside the output, which also
  // holds its node store; the result then moves through `<final>.partial`.
  const fs::path dir = fs::path(final_path).parent_path();
  const fs::path scratch = dir / ("." + task.name + ".tilemaker");
  const std::string partial = final_path + ".partial";
  const std::string tiles = (scratch / "tiles.mbtiles").string();
  std::error_code ec;
  fs::remove_all(scratch, ec);
  fs::remove(partial, ec);

  pack::TilemakerRun run = run_;
  run.scratch_dir = scratch.string();
  Status st = pack::RunTilemaker(task.pbf, tiles, bounds, run, [this] { return !cancel_.load(); });
  TileProvenance prov;
  if (st.ok()) st = MakeTileProvenance(task.pbf, FileName(run.process), FileName(run.config), &prov);
  if (st.ok()) st = WriteTileProvenance(tiles, prov);
  if (st.ok() && cancel_) st = Status::Error(kInterrupted, "cancelled");
  if (st.ok()) {
    fs::rename(tiles, partial, ec);
    if (!ec) fs::rename(partial, final_path, ec);
    if (ec) st = Status::Error(kIoError, "cannot move the tiles to " + final_path + ": " + ec.message());
  }
  fs::remove_all(scratch, ec);
  if (!st.ok()) {
    fs::remove(partial, ec);
    return st;
  }
  *out = final_path;
  return Status::Ok();
}

void OsmTileBuild::Run() {
  SetLogThreadName("osm-tiles");
  FV_LOG_INFO("osm tiles: " << tasks_.size() << " sets to build");
  auto finish = [this] {
    std::lock_guard<std::mutex> lock(mu_);
    progress_.current.clear();
    progress_.finished = true;
    progress_.cancelled = cancel_;
  };
  auto fail = [this](const std::string& line) {
    FV_LOG_WARNING("osm tiles: " << line);
    std::lock_guard<std::mutex> lock(mu_);
    errors_.push_back(line);
  };

  // A missing tilemaker or profile stops the whole build with one line.
#ifdef _WIN32
  if (!tasks_.empty()) {
    fail("tiles from .osm.pbf need tilemaker, which the Windows build does not run");
    finish();
    return;
  }
#else
  if (!tasks_.empty()) {
    std::string binary;
    Status found = pack::FindTilemaker(run_.binary, &binary);
    std::error_code ec;
    if (found.ok() && (run_.config.empty() || !fs::is_regular_file(run_.config, ec)))
      found = Status::Error(kNotFound, "tilemaker config not found: " +
                                           (run_.config.empty() ? std::string("none installed") : run_.config));
    if (found.ok() && (run_.process.empty() || !fs::is_regular_file(run_.process, ec)))
      found = Status::Error(kNotFound, "tilemaker profile not found: " +
                                           (run_.process.empty() ? std::string("none installed") : run_.process));
    if (!found.ok()) {
      fail(found.message);
      finish();
      return;
    }
  }
#endif

  Catalog cat;
  const Status opened = cat.Open(catalog_path_);
  if (!opened.ok()) fail("catalog " + catalog_path_ + ": " + opened.message);

  for (size_t i = 0; i < tasks_.size() && !cancel_; ++i) {
    const OsmTileTask& task = tasks_[i];
    {
      std::lock_guard<std::mutex> lock(mu_);
      progress_.current = task.name;
    }
    std::string out;
    const auto start = std::chrono::steady_clock::now();
    const Status st = BuildOne(task, &out);
    if (st.code == kInterrupted) break;
    if (!st.ok()) {
      fail(task.name + ": " + st.message);
    } else {
      const double secs =
          std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
      FV_LOG_INFO("osm tiles: " << task.name << " -> " << out << " in " << secs << " s");
      // The row's data source is rescanned so it reads current and draws.
      if (opened.ok()) {
        std::vector<DataSourceRow> sources;
        Status s = cat.DataSources(&sources);
        for (const DataSourceRow& ds : sources) {
          if (!s.ok() || ds.format != "osm" || !PathWithin(task.pbf, ds.path)) continue;
          int frames = 0;
          s = cat.Scan(ds.id, &frames);
        }
        if (!s.ok()) fail(task.name + ": built, but the catalog was not updated: " + s.message);
      }
      std::lock_guard<std::mutex> lock(mu_);
      built_.push_back(out);
      ++progress_.landed;
    }
    std::lock_guard<std::mutex> lock(mu_);
    ++progress_.done;
    progress_.current.clear();
  }
  if (cancel_) FV_LOG_INFO("osm tiles: cancelled");
  finish();
}

}  // namespace desk
}  // namespace fv
