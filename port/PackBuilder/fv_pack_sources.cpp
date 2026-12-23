// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_sources.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <mutex>
#include <system_error>

#include "fv_osm_pbf_header.h"
#include "fv_osm_provenance.h"
#include "fvkit/catalog/catalog.h"

namespace fv {
namespace pack {

namespace fs = std::filesystem;

namespace {

std::string FileName(const std::string& path) { return fs::path(path).filename().string(); }

/// Same file, allowing for one path being a symlinked or unnormalised spelling of the other.
bool SamePath(const std::string& a, const std::string& b) {
  if (a == b) return true;
  std::error_code ec;
  return fs::equivalent(a, b, ec) && !ec;
}

int64_t FileSize(const std::string& path) {
  std::error_code ec;
  const auto n = fs::file_size(path, ec);
  return ec ? 0 : static_cast<int64_t>(n);
}

/// Slack when comparing edges, about a metre: an extract cut to an area's
/// printed bounds differs from the area by their rounding.
constexpr double kEdgeTol = 1e-5;

bool Contains(const GeoRect& outer, const PackBounds& a) {
  if (outer.CrossesAntimeridian()) return false;
  return outer.ll.lat <= a.south + kEdgeTol && outer.ll.lon <= a.west + kEdgeTol &&
         outer.ur.lat >= a.north - kEdgeTol && outer.ur.lon >= a.east - kEdgeTol;
}

double Area(const GeoRect& r) {
  const double w = r.CrossesAntimeridian() ? 360.0 - (r.ll.lon - r.ur.lon) : r.ur.lon - r.ll.lon;
  return std::max(0.0, r.ur.lat - r.ll.lat) * std::max(0.0, w);
}

double OverlapArea(const GeoRect& r, const PackBounds& a) {
  if (r.CrossesAntimeridian()) return 0.0;
  const double w = std::min(r.ur.lon, a.east) - std::max(r.ll.lon, a.west);
  const double h = std::min(r.ur.lat, a.north) - std::max(r.ll.lat, a.south);
  return w > 0 && h > 0 ? w * h : 0.0;
}

/// "north edge", "north and east edges": the sides where `area` runs past `r`.
std::string ShortSides(const GeoRect& r, const PackBounds& a) {
  std::vector<std::string> sides;
  if (a.north > r.ur.lat + kEdgeTol) sides.push_back("north");
  if (a.east > r.ur.lon + kEdgeTol) sides.push_back("east");
  if (a.south < r.ll.lat - kEdgeTol) sides.push_back("south");
  if (a.west < r.ll.lon - kEdgeTol) sides.push_back("west");
  std::string text;
  for (size_t i = 0; i < sides.size(); ++i) {
    if (i > 0) text += i + 1 == sides.size() ? " and " : ", ";
    text += sides[i];
  }
  return text + (sides.size() == 1 ? " edge" : " edges");
}

/// Where `pbf`'s data ends, remembered while its size and mtime stand. False
/// when the file cannot be read.
bool DataBounds(const std::string& pbf, GeoRect* out) {
  struct Entry {
    int64_t size = 0, mtime = 0;
    bool ok = false;
    GeoRect bounds;
  };
  static std::mutex mu;
  static std::map<std::string, Entry> cache;
  Entry e;
  if (!StatSourceFile(pbf, &e.size, &e.mtime).ok()) return false;
  std::lock_guard<std::mutex> lock(mu);
  const auto it = cache.find(pbf);
  if (it != cache.end() && it->second.size == e.size && it->second.mtime == e.mtime) {
    *out = it->second.bounds;
    return it->second.ok;
  }
  PbfBoundsSource source = PbfBoundsSource::kHeader;
  e.ok = PbfDataBounds(pbf, &e.bounds, &source).ok();
  cache[pbf] = e;
  *out = e.bounds;
  return e.ok;
}

/// The warning for a pbf whose data stops short of `area`, or "".
std::string ThinEdges(const std::string& pbf, const PackBounds& area) {
  GeoRect data;
  if (!DataBounds(pbf, &data) || Contains(data, area)) return std::string();
  return FileName(pbf) + " has little or no data along the " + ShortSides(data, area) +
         " of the area.";
}

/// "a", "a and b", "a, b and c", "a, b, c and 2 more".
std::string NameList(const std::vector<std::string>& paths) {
  const size_t shown = std::min<size_t>(paths.size(), paths.size() > 4 ? 3 : 4);
  std::string text;
  for (size_t i = 0; i < shown; ++i) {
    const bool last = i + 1 == shown && shown == paths.size();
    if (i > 0) text += last ? " and " : ", ";
    text += FileName(paths[i]);
  }
  if (shown < paths.size()) text += " and " + std::to_string(paths.size() - shown) + " more";
  return text;
}

SourceResult FromTileStatus(const std::string& status) {
  if (status == "missing") return SourceResult::kTilesMissing;
  if (status == "stale") return SourceResult::kTilesStale;
  return SourceResult::kOk;
}

std::string TilesMessage(SourceResult result, const std::string& pbf) {
  if (result == SourceResult::kTilesMissing) return "Tiles for " + FileName(pbf) + " are not built yet.";
  if (result == SourceResult::kTilesStale)
    return "Tiles for " + FileName(pbf) + " are out of date with the extract.";
  return std::string();
}

bool SameBounds(const PackBounds& a, const PackBounds& b) {
  constexpr double kTol = 1e-9;
  return std::fabs(a.west - b.west) < kTol && std::fabs(a.south - b.south) < kTol &&
         std::fabs(a.east - b.east) < kTol && std::fabs(a.north - b.north) < kTol;
}

}  // namespace

Status CatalogOsmExtracts(const Catalog& catalog, std::vector<OsmExtract>* out) {
  std::vector<CoverageRow> rows;
  const Status st = catalog.SelectByGeoRect(GeoRect::World(), &rows);
  if (!st.ok()) return st;
  std::vector<OsmExtract> extracts;
  for (const CoverageRow& r : rows) {
    if (r.format != "osm" || r.source_path.empty()) continue;
    const bool seen = std::any_of(extracts.begin(), extracts.end(),
                                  [&](const OsmExtract& e) { return e.pbf == r.source_path; });
    if (!seen) extracts.push_back(OsmExtract{r.source_path, r.path, r.bounds, r.tile_status});
  }
  std::sort(extracts.begin(), extracts.end(),
            [](const OsmExtract& a, const OsmExtract& b) { return a.pbf < b.pbf; });
  *out = std::move(extracts);
  return Status::Ok();
}

SourceResolution ResolveOsmSources(const std::vector<OsmExtract>& extracts, const PackBounds& area) {
  SourceResolution r;
  if (!area.Valid()) return r;
  if (extracts.empty()) {
    r.result = SourceResult::kNoExtracts;
    r.message = "No OpenStreetMap extract (.osm.pbf) is in the map catalog.";
    return r;
  }

  const OsmExtract* best = nullptr;
  double best_area = 0;
  int64_t best_size = 0;
  std::string best_thin;
  for (const OsmExtract& e : extracts) {
    if (!Contains(e.bounds, area)) continue;
    const double a = Area(e.bounds);
    const int64_t size = FileSize(e.pbf);
    const std::string thin = ThinEdges(e.pbf, area);
    const bool smaller = best != nullptr &&
                         (a < best_area || (a == best_area && (size < best_size ||
                                                               (size == best_size && e.pbf < best->pbf))));
    const bool better = best == nullptr || (thin.empty() != best_thin.empty() ? thin.empty() : smaller);
    if (better) {
      best = &e;
      best_area = a;
      best_size = size;
      best_thin = thin;
    }
  }
  if (best != nullptr) {
    r.pbf = best->pbf;
    r.tiles = best->tiles;
    r.warning = best_thin;
    r.result = FromTileStatus(best->tile_status);
    r.message = TilesMessage(r.result, r.pbf);
    return r;
  }

  std::vector<std::pair<double, const OsmExtract*>> overlap;
  for (const OsmExtract& e : extracts) {
    const double a = OverlapArea(e.bounds, area);
    if (a > 0) overlap.emplace_back(a, &e);
  }
  if (overlap.empty()) {
    r.result = SourceResult::kNoCover;
    r.message = "No OpenStreetMap extract in the catalog covers the area.";
    return r;
  }
  std::stable_sort(overlap.begin(), overlap.end(),
                   [](const auto& a, const auto& b) { return a.first > b.first; });
  for (const auto& o : overlap) r.overlapping.push_back(o.second->pbf);
  r.result = SourceResult::kPartialCover;
  if (overlap.size() == 1) {
    const OsmExtract& e = *overlap.front().second;
    r.message = FileName(e.pbf) + " covers only part of the area (" + ShortSides(e.bounds, area) + ").";
  } else {
    r.message = "The area spans " + NameList(r.overlapping) + "; no one extract covers all of it.";
  }
  return r;
}

SourceResolution ApplyCatalogSources(const std::vector<OsmExtract>& extracts, PackJob* job) {
  job->sources_mode = SourcesMode::kCatalog;
  if (!job->bounds.Valid()) return SourceResolution{};

  std::error_code ec;
  const bool resolved_here = job->sources_bounds.Valid() && SameBounds(job->sources_bounds, job->bounds);
  std::string thin;
  bool replace = false;
  if (resolved_here && job->graph_sources.size() == 1) {
    thin = ThinEdges(job->graph_sources.front(), job->bounds);
    if (!thin.empty()) {
      const SourceResolution other = ResolveOsmSources(extracts, job->bounds);
      replace = !other.pbf.empty() && other.warning.empty();
    }
  }
  if (resolved_here && !replace && job->graph_sources.size() == 1 && fs::is_regular_file(job->tiles_source, ec) &&
      fs::is_regular_file(job->graph_sources.front(), ec)) {
    SourceResolution r;
    r.kept = true;
    r.pbf = job->graph_sources.front();
    r.tiles = job->tiles_source;
    r.result = SourceResult::kOk;
    r.warning = thin;
    // Only staleness is taken from the catalog: the kept files exist, so they are not missing.
    for (const OsmExtract& e : extracts) {
      if (SamePath(e.pbf, r.pbf) && e.tile_status == "stale") r.result = SourceResult::kTilesStale;
    }
    r.message = TilesMessage(r.result, r.pbf);
    return r;
  }

  SourceResolution r = ResolveOsmSources(extracts, job->bounds);
  // The catalog may predate a deleted tile set.
  if (r.result != SourceResult::kTilesMissing && !r.pbf.empty() && !fs::is_regular_file(r.tiles, ec)) {
    r.result = SourceResult::kTilesMissing;
    r.message = TilesMessage(r.result, r.pbf);
  }
  if (!r.pbf.empty()) {
    job->tiles_source = r.tiles;
    job->graph_sources = {r.pbf};
    job->sources_bounds = job->bounds;
  } else {
    job->tiles_source.clear();
    job->graph_sources.clear();
    job->sources_bounds = PackBounds{};
  }
  return r;
}

Status CheckCatalogSources(const PackJob& job) {
  if (job.sources_mode != SourcesMode::kCatalog) return Status::Ok();
  if (job.tiles_source.empty() || job.graph_sources.size() != 1) {
    return Status::Error(kInvalidArg, "the job's sources are not resolved from the catalog");
  }
  const std::string& pbf = job.graph_sources.front();
  TileCheck check;
  const Status st = CheckTileStatus(pbf, job.tiles_source, &check);
  if (st.code == kInvalidArg) {
    return Status::Error(kInvalidArg, job.tiles_source + " was not built from " + FileName(pbf));
  }
  if (!st.ok()) return st;
  if (check.status == TileStatus::kMissing) {
    return Status::Error(kNotFound, TilesMessage(SourceResult::kTilesMissing, pbf));
  }
  if (check.status == TileStatus::kStale) {
    return Status::Error(kInvalidArg, TilesMessage(SourceResult::kTilesStale, pbf));
  }
  return Status::Ok();
}

}  // namespace pack
}  // namespace fv
