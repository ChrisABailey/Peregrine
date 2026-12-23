// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_desk_pack_builder.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <utility>

#include "fv_desk_route_key.h"
#include "fv_desk_user_settings.h"
#ifdef FV_PACK_HAVE_CURL
#include "fv_pack_http_curl.h"
#endif
#include "fv_pack_mbtiles_cut.h"
#include "fv_pack_tilemaker.h"
#include "fvkit/app/source_spec.h"
#include "fvkit/canvas/canvas.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/feature/style.h"
#include "fvkit/overlay/feature_overlay.h"
#include "fvkit/overlay/manager.h"
#include "fvkit/overlay/point_overlay.h"

namespace fv {
namespace desk {

namespace fs = std::filesystem;

namespace {

std::string Lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool HasExtension(const std::string& path, std::initializer_list<const char*> exts) {
  const std::string ext = Lower(fs::path(path).extension().string());
  for (const char* e : exts)
    if (ext == e) return true;
  return false;
}

/// The box with west <= east and south <= north.
pack::PackBounds Ordered(pack::PackBounds b) {
  if (b.west > b.east) std::swap(b.west, b.east);
  if (b.south > b.north) std::swap(b.south, b.north);
  return b;
}

/// True when `path` is `root` or lies under it.
bool Under(const std::string& path, const std::string& root) {
  if (root.empty() || path.compare(0, root.size(), root) != 0) return false;
  return path.size() == root.size() || path[root.size()] == '/' || path[root.size()] == '\\' ||
         root.back() == '/' || root.back() == '\\';
}

}  // namespace

// MARK: Offers

bool PointOnlyCache::PointsOnly(const std::shared_ptr<IFeatureLayer>& layer) {
  if (!layer) return false;
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                [](const Entry& e) { return e.layer.expired(); }),
                 entries_.end());
  uint64_t revision = 0;
  const bool tracked = layer->Revision(&revision);
  auto it = std::find_if(entries_.begin(), entries_.end(),
                         [&](const Entry& e) { return e.layer.lock() == layer; });
  if (tracked && it != entries_.end() && it->revision == revision) return it->points_only;

  bool points_only = false;
  const GeometryType declared = layer->Schema().geometry_type;
  if (declared == GeometryType::kPoint || declared == GeometryType::kMultiPoint) {
    points_only = layer->Count() > 0;
  } else if (declared == GeometryType::kGeometry) {
    std::vector<Feature> all;
    points_only = layer->All(&all).ok() && !all.empty() &&
                  std::all_of(all.begin(), all.end(), [](const Feature& f) {
                    return f.geometry.type == GeometryType::kPoint ||
                           f.geometry.type == GeometryType::kMultiPoint;
                  });
  }
  if (!tracked) return points_only;
  if (it == entries_.end()) {
    entries_.push_back(Entry{layer, revision, points_only});
  } else {
    it->revision = revision;
    it->points_only = points_only;
  }
  return points_only;
}

std::vector<PackOverlayOffer> OpenPackOverlays(const OverlayManager& overlays, const pack::PackBounds& bounds,
                                               PointOnlyCache* cache) {
  std::vector<PackOverlayOffer> out;
  if (!bounds.Valid()) return out;
  const GeoRect area = bounds.ToGeoRect();
  PointOnlyCache local;
  if (cache == nullptr) cache = &local;
  // Overlays() is bottom-up; the dialog lists the top of the stack first.
  const auto& all = overlays.Overlays();
  for (auto it = all.rbegin(); it != all.rend(); ++it) {
    Overlay* o = it->get();
    PackOverlayOffer offer;
    if (const auto* f = dynamic_cast<const FeatureOverlay*>(o)) {
      if (f->from_source() || f->layer() == nullptr || f->file_spec().empty()) continue;
      const app::SourceSpec spec = app::SplitSourceSpec(f->file_spec());
      if (!HasExtension(spec.path, {".gpkg", ".geojson", ".json"})) continue;
      GeoRect extent;
      if (!f->layer()->Extent(&extent).ok() || !extent.Intersects(area)) continue;
      offer = PackOverlayOffer{spec.path, spec.layer, f->Name(), true, cache->PointsOnly(f->layer())};
    } else if (const auto* p = dynamic_cast<const PointOverlay*>(o)) {
      if (p->file_spec().empty()) continue;
      const app::SourceSpec spec = app::SplitSourceSpec(p->file_spec());
      if (!HasExtension(spec.path, {".fvpoints"})) continue;
      const bool meets = std::any_of(p->points().begin(), p->points().end(),
                                     [&](const MapPoint& m) { return area.Contains(m.position); });
      if (!meets) continue;
      offer = PackOverlayOffer{spec.path, spec.layer, o->Name(), false, true};
    } else {
      continue;
    }
    const bool seen = std::any_of(out.begin(), out.end(), [&](const PackOverlayOffer& e) {
      return e.path == offer.path && e.table == offer.table;
    });
    if (!seen) out.push_back(std::move(offer));
  }
  return out;
}

PackElevationCover CatalogElevationCover(const Catalog& catalog, const pack::PackBounds& bounds) {
  PackElevationCover out;
  if (!bounds.Valid()) return out;
  std::vector<DataSourceRow> sources;
  if (!catalog.DataSources(&sources).ok()) return out;
  std::vector<CoverageRow> cover;
  if (!catalog.SelectByGeoRect(bounds.ToGeoRect(), &cover).ok()) return out;
  std::vector<std::string> lidar, dted;
  std::vector<GeoRect> rects;
  for (const DataSourceRow& s : sources) {
    if (s.format != "dted" && s.format != "lidar") continue;
    bool covers = false;
    for (const CoverageRow& c : cover) {
      if (c.format != s.format || !Under(c.path, s.path)) continue;
      covers = true;
      rects.push_back(c.bounds);
    }
    if (covers) (s.format == "lidar" ? lidar : dted).push_back(s.path);
  }
  out.lidar = !lidar.empty();
  out.dted = !dted.empty();
  // Lidar first: the graph builder prefers it where both cover a node.
  out.sources = std::move(lidar);
  out.sources.insert(out.sources.end(), dted.begin(), dted.end());
  if (rects.empty()) return out;
  // Cell centres of the same grid the graph build's report samples.
  constexpr int kGrid = 64;
  int hits = 0;
  for (int r = 0; r < kGrid; ++r) {
    const double lat = bounds.south + (r + 0.5) * (bounds.north - bounds.south) / kGrid;
    for (int c = 0; c < kGrid; ++c) {
      const double lon = bounds.west + (c + 0.5) * (bounds.east - bounds.west) / kGrid;
      const bool in = std::any_of(rects.begin(), rects.end(), [&](const GeoRect& g) {
        return lat >= g.ll.lat && lat <= g.ur.lat && lon >= g.ll.lon && lon <= g.ur.lon;
      });
      if (in) ++hits;
    }
  }
  out.covered = static_cast<double>(hits) / (kGrid * kGrid);
  return out;
}

int64_t EstimateTiles(const pack::PackBounds& bounds, int min_zoom, int max_zoom) {
  if (!bounds.Valid()) return 0;
  int64_t n = 0;
  for (int z = std::max(0, min_zoom); z <= max_zoom; ++z) {
    const pack::TileRange t = pack::TilesCovering(bounds, z);
    n += int64_t(t.x1 - t.x0 + 1) * int64_t(t.y1 - t.y0 + 1);
  }
  return n;
}

// MARK: PackBuildJob

PackBuildJob::PackBuildJob(pack::PackJob job, pack::PackDefaults defaults, std::string out_dir,
                           pack::PackBuildOptions options)
    : job_(std::move(job)),
      defaults_(std::move(defaults)),
      out_dir_(std::move(out_dir)),
      options_(std::move(options)) {
  worker_ = std::thread([this] { Run(); });
}

PackBuildJob::~PackBuildJob() {
  Cancel();
  Wait();
}

void PackBuildJob::Run() {
  pack::PackReport report;
  const Status st = pack::BuildPack(job_, defaults_, out_dir_, options_, &report,
                                    [this](double fraction, const std::string& step) {
                                      std::lock_guard<std::mutex> lock(mu_);
                                      progress_.fraction = fraction;
                                      progress_.step = step;
                                      return !cancel_.load();
                                    });
  std::lock_guard<std::mutex> lock(mu_);
  result_ = st;
  report_ = std::move(report);
  progress_.finished = true;
}

PackBuildProgress PackBuildJob::Progress() const {
  std::lock_guard<std::mutex> lock(mu_);
  return progress_;
}

void PackBuildJob::Cancel() { cancel_ = true; }

void PackBuildJob::Wait() {
  if (worker_.joinable()) worker_.join();
}

Status PackBuildJob::result() const {
  std::lock_guard<std::mutex> lock(mu_);
  return result_;
}

pack::PackReport PackBuildJob::report() const {
  std::lock_guard<std::mutex> lock(mu_);
  return report_;
}

std::string PackBuildJob::Summary() const {
  std::lock_guard<std::mutex> lock(mu_);
  if (!progress_.finished) return "Building…";
  if (result_.code == kInterrupted) return "Build cancelled.";
  if (!result_.ok()) {
    std::string s = "Build failed: " + result_.message;
    for (const std::string& p : report_.problems) s += "\n  " + p;
    return s;
  }
  char line[256];
  std::string s = "Built " + report_.pack_dir;
  if (!report_.zip_path.empty()) s += "\nand " + report_.zip_path;
  std::snprintf(line, sizeof line, "\n%lld tiles (z%d–%d)",
                static_cast<long long>(report_.tiles.tiles), report_.tiles.min_zoom,
                report_.tiles.max_zoom);
  s += line;
  if (report_.graph.nodes > 0) {
    std::snprintf(line, sizeof line, ", road graph %lld nodes / %lld arcs%s",
                  static_cast<long long>(report_.graph.nodes),
                  static_cast<long long>(report_.graph.arcs),
                  report_.graph.has_elevation ? " with heights" : ", no elevation");
    s += line;
  }
  std::snprintf(line, sizeof line, ", %d points", report_.points.points);
  s += line;
  return s;
}

// MARK: TideStationLookup

TideStationLookup::TideStationLookup(pack::PackBounds bounds, std::string station,
                                     pack::NoaaTideOptions options)
    : bounds_(bounds), station_(std::move(station)), options_(std::move(options)) {
  worker_ = std::thread([this] {
    pack::TideStationChoice choice;
    const Status st = pack::ResolveTideStation(bounds_, station_, options_, &choice);
    std::lock_guard<std::mutex> lock(mu_);
    result_ = st;
    choice_ = choice;
    finished_ = true;
  });
}

TideStationLookup::~TideStationLookup() { Wait(); }

bool TideStationLookup::finished() const {
  std::lock_guard<std::mutex> lock(mu_);
  return finished_;
}

void TideStationLookup::Wait() {
  if (worker_.joinable()) worker_.join();
}

Status TideStationLookup::result() const {
  std::lock_guard<std::mutex> lock(mu_);
  return result_;
}

pack::TideStationChoice TideStationLookup::choice() const {
  std::lock_guard<std::mutex> lock(mu_);
  return choice_;
}

// MARK: PackBuilderModel

PackBuilderModel::PackBuilderModel(pack::PackDefaults defaults, ElevationFinder elevation)
    : defaults_(std::move(defaults)), elevation_finder_(std::move(elevation)) {
  // No schema leaves the settings pages empty; the rest of the builder works without them.
  schema_loaded_ = !defaults_.ini_schema.empty() && pack::ReadIniSchema(defaults_.ini_schema, &schema_).ok();
#ifdef FV_PACK_HAVE_CURL
  tide_options_.http = pack::CurlHttpGet();
#endif
}

void PackBuilderModel::SetJob(pack::PackJob job) {
  job.bounds = Ordered(job.bounds);
  job_ = std::move(job);
  dirty_ = true;
  ResolveSources();
  RefreshElevation();
  Changed();
}

void PackBuilderModel::SetBounds(const pack::PackBounds& bounds) {
  const pack::PackBounds b = Ordered(bounds);
  if (b.west == job_.bounds.west && b.south == job_.bounds.south && b.east == job_.bounds.east &&
      b.north == job_.bounds.north)
    return;
  job_.bounds = b;
  dirty_ = true;
  ResolveSources();
  RefreshElevation();
  Changed();
}

Status PackBuilderModel::Open(const std::string& path) {
  pack::PackJob job;
  const Status st = pack::ReadPackJob(path, &job);
  if (!st.ok()) return st;
  // The file's choice stands; it does not follow the area's coverage.
  elevation_chosen_ = true;
  const std::string tiles = job.tiles_source;
  const std::vector<std::string> graph = job.graph_sources;
  SetJob(std::move(job));
  job_path_ = path;
  // A catalog-mode job resolved again on opening differs from its file.
  dirty_ = job_.tiles_source != tiles || job_.graph_sources != graph;
  Changed();
  return Status::Ok();
}

// MARK: Tiles and roads from the catalog

void PackBuilderModel::SetExtractFinder(ExtractFinder finder) {
  extract_finder_ = std::move(finder);
  RefreshSources();
}

void PackBuilderModel::NewJob(pack::SourcesMode mode) {
  pack::PackJob job;
  job.sources_mode = mode;
  elevation_chosen_ = false;
  SetJob(std::move(job));
  job_path_.clear();
  dirty_ = false;
  Changed();
}

void PackBuilderModel::SetSourcesMode(pack::SourcesMode mode) {
  if (mode == job_.sources_mode) return;
  job_.sources_mode = mode;
  if (mode == pack::SourcesMode::kManual) {
    job_.sources_bounds = pack::PackBounds{};
    sources_ = pack::SourceResolution{};
  }
  ResolveSources();
  dirty_ = true;
  Changed();
}

void PackBuilderModel::RefreshSources() {
  extracts_ = extract_finder_ ? extract_finder_() : std::vector<pack::OsmExtract>{};
  if (ResolveSources()) dirty_ = true;
  RefreshElevation();
  // Tile status can change with the paths unchanged.
  Changed();
}

bool PackBuilderModel::ResolveSources() {
  if (job_.sources_mode != pack::SourcesMode::kCatalog) return false;
  const std::string tiles = job_.tiles_source;
  const std::vector<std::string> graph = job_.graph_sources;
  sources_ = pack::ApplyCatalogSources(extracts_, &job_);
  return job_.tiles_source != tiles || job_.graph_sources != graph;
}

std::string PackBuilderModel::SourcesText() const {
  if (job_.sources_mode != pack::SourcesMode::kCatalog) return std::string();
  const pack::SourceResolution& r = sources_;
  if (r.result == pack::SourceResult::kNoArea) return std::string();
  if (r.pbf.empty()) return r.message;
  const char* status = r.result == pack::SourceResult::kTilesMissing ? "tiles not built"
                       : r.result == pack::SourceResult::kTilesStale ? "tiles out of date"
                                                                      : "tiles current";
  return "OpenStreetMap: " + fs::path(r.pbf).filename().string() + " \u2014 " + status;
}

Status PackBuilderModel::Save(const std::string& path) {
  TakeAppState();
  const Status st = pack::WritePackJob(job_, path);
  if (!st.ok()) return st;
  job_path_ = path;
  dirty_ = false;
  Changed();
  return Status::Ok();
}

// MARK: Feature overlays

void PackBuilderModel::SetOverlays(const OverlayManager* overlays) {
  overlays_ = overlays;
  RefreshOverlayOffers();
}

void PackBuilderModel::RefreshOverlayOffers() {
  if (overlays_ == nullptr) return;
  SetOverlayOffers(OpenPackOverlays(*overlays_, job_.bounds, &point_cache_));
}

void PackBuilderModel::SetOverlayOffers(std::vector<PackOverlayOffer> offers) {
  const bool same = offers.size() == overlay_offers_.size() &&
                    std::equal(offers.begin(), offers.end(), overlay_offers_.begin(),
                               [](const PackOverlayOffer& a, const PackOverlayOffer& b) {
                                 return a.path == b.path && a.table == b.table && a.label == b.label &&
                                        a.can_layer == b.can_layer && a.can_points == b.can_points;
                               });
  if (same) return;
  overlay_offers_ = std::move(offers);
  Changed();
}

namespace {

bool IsPoints(const pack::PointSource& s, const std::string& path, const std::string& table) {
  return s.path == path && s.layer == table;
}

bool IsLayer(const pack::LayerSource& s, const std::string& path, const std::string& table) {
  return s.path == path && s.table == table;
}

/// The file name, with the table when one is named.
std::string FileLabel(const std::string& path, const std::string& table) {
  std::string label = fs::path(path).filename().string();
  if (!table.empty()) label += " (" + table + ")";
  return label;
}

}  // namespace

std::vector<PackOverlayRow> PackBuilderModel::OverlayRows() const {
  auto role_of = [this](const std::string& path, const std::string& table) {
    for (const pack::PointSource& p : job_.points)
      if (IsPoints(p, path, table)) return PackRole::kPoints;
    for (const pack::LayerSource& l : job_.layers)
      if (IsLayer(l, path, table)) return l.visible ? PackRole::kLayerOn : PackRole::kLayerOff;
    return PackRole::kNotInPack;
  };
  auto offered = [this](const std::string& path, const std::string& table) {
    return std::any_of(overlay_offers_.begin(), overlay_offers_.end(),
                       [&](const PackOverlayOffer& o) { return o.path == path && o.table == table; });
  };
  std::vector<PackOverlayRow> rows;
  for (const PackOverlayOffer& o : overlay_offers_)
    rows.push_back(PackOverlayRow{o.path, o.table, o.label, role_of(o.path, o.table), o.can_layer,
                                  o.can_points, true});
  auto listed = [&rows](const std::string& path, const std::string& table) {
    return std::any_of(rows.begin(), rows.end(),
                       [&](const PackOverlayRow& r) { return r.path == path && r.table == table; });
  };
  for (const pack::PointSource& p : job_.points) {
    if (offered(p.path, p.layer) || listed(p.path, p.layer)) continue;
    rows.push_back(PackOverlayRow{p.path, p.layer, FileLabel(p.path, p.layer), PackRole::kPoints, false,
                                  true, false});
  }
  for (const pack::LayerSource& l : job_.layers) {
    if (offered(l.path, l.table) || listed(l.path, l.table)) continue;
    rows.push_back(PackOverlayRow{l.path, l.table, FileLabel(l.path, l.table),
                                  l.visible ? PackRole::kLayerOn : PackRole::kLayerOff, true, false, false});
  }
  return rows;
}

Status PackBuilderModel::SetOverlayRole(size_t row, PackRole role) {
  const std::vector<PackOverlayRow> rows = OverlayRows();
  if (row >= rows.size()) return Status::Error(kInvalidArg, "no such overlay row");
  const PackOverlayRow& r = rows[row];
  if (role == r.role) return Status::Ok();
  const bool layer = role == PackRole::kLayerOn || role == PackRole::kLayerOff;
  if (layer && !r.can_layer) return Status::Error(kInvalidArg, r.label + " cannot be a layer");
  if (role == PackRole::kPoints) {
    if (!r.can_points) return Status::Error(kInvalidArg, r.label + " holds more than points");
    if (!job_.points.empty()) return Status::Error(kInvalidArg, "another overlay already supplies the points");
  }

  auto& layers = job_.layers;
  const auto in_layers = std::find_if(layers.begin(), layers.end(),
                                      [&](const pack::LayerSource& l) { return IsLayer(l, r.path, r.table); });
  if (layer && in_layers != layers.end()) {
    // On and off at first switch in place, keeping the entry's name and position.
    in_layers->visible = role == PackRole::kLayerOn;
  } else {
    if (in_layers != layers.end()) layers.erase(in_layers);
    auto& pts = job_.points;
    pts.erase(std::remove_if(pts.begin(), pts.end(),
                             [&](const pack::PointSource& p) { return IsPoints(p, r.path, r.table); }),
              pts.end());
    if (layer) {
      pack::LayerSource l;
      l.path = r.path;
      l.table = r.table;
      l.visible = role == PackRole::kLayerOn;
      layers.push_back(std::move(l));
    } else if (role == PackRole::kPoints) {
      pts.push_back(pack::PointSource{r.path, r.table, {}});
    }
  }
  dirty_ = true;
  Changed();
  return Status::Ok();
}

// MARK: Peregrine's state

std::string PackBuilderModel::StyleSetting(const char* key, const std::string& shipped) const {
  const std::string path = user_ ? user_->Get(key) : std::string();
  if (path.empty()) return std::string();
  std::error_code ec;
  if (path == shipped || (!shipped.empty() && fs::equivalent(path, shipped, ec))) return std::string();
  return path;
}

std::string PackBuilderModel::StylesText() const {
  auto describe = [this](const char* key, const std::string& shipped) {
    const std::string path = StyleSetting(key, shipped);
    if (path.empty()) return shipped.empty() ? std::string("none") : DefaultText(shipped);
    std::string text = fs::path(path).filename().string();
    if (!fs::is_regular_file(path)) text += " (not found)";
    return text;
  };
  return "Light: " + describe(kOsmStyleKey, defaults_.style_light) + " · Dark: " +
         describe(kOsmStyleDarkKey, defaults_.style_dark);
}

std::map<std::string, routing::ProfileOverrides> PackBuilderModel::RuleAdjustments() const {
  std::map<std::string, routing::ProfileOverrides> out;
  if (user_ == nullptr) return out;
  const std::string& path = job_.rules.empty() ? defaults_.rules : job_.rules;
  std::shared_ptr<const routing::RouteRules> rules;
  if (path.empty() || !routing::RouteRules::Load(path, &rules).ok()) return out;
  const std::string prefix = kRouteAdjustmentsPrefix;
  for (const std::string& key : user_->Keys()) {
    if (key.compare(0, prefix.size(), prefix) != 0) continue;
    const std::string name = key.substr(prefix.size());
    const routing::RouteProfile* shipped = rules->Find(name);
    routing::LegendStopChoices stops;
    if (shipped == nullptr || !ParseStopChoices(user_->Get(key), &stops)) continue;
    // Rejected positions leave the profile as shipped, as the planner does.
    routing::ProfileOverrides overrides;
    if (!routing::OverridesFromStops(*shipped, stops, &overrides).ok() || overrides.empty()) continue;
    out[name] = std::move(overrides);
  }
  return out;
}

std::string PackBuilderModel::RulesAdjustmentText() const {
  const auto adjustments = RuleAdjustments();
  if (adjustments.empty()) return "Route weights: as shipped";
  std::string text = "Route weights: adjusted for ";
  for (auto it = adjustments.begin(); it != adjustments.end(); ++it) {
    if (it != adjustments.begin()) text += ", ";
    text += it->first;
  }
  return text;
}

void PackBuilderModel::TakeAppState() {
  job_.rule_adjustments = RuleAdjustments();
  if (user_) {
    // A missing file is a warning; the job then names none and the build takes the shipped style.
    auto take = [this](const char* key, const std::string& shipped) {
      const std::string path = StyleSetting(key, shipped);
      return fs::is_regular_file(path) ? path : std::string();
    };
    job_.style_light = take(kOsmStyleKey, defaults_.style_light);
    job_.style_dark = take(kOsmStyleDarkKey, defaults_.style_dark);
  }
  if (elevation_finder_) {
    job_.elevation = job_.include_elevation ? elevation_cover_.sources : std::vector<std::string>{};
  }
  if (overlays_ == nullptr) return;
  // Layers whose overlay is open take its name and style and its place in the
  // stack. `layers.files` lists the bottom layer first, so the stack's order
  // (bottom-up) is the pack's; layers not open stay below them, in their order.
  std::vector<pack::LayerSource> open, closed = job_.layers;
  for (const std::shared_ptr<Overlay>& o : overlays_->Overlays()) {
    const auto* f = dynamic_cast<const FeatureOverlay*>(o.get());
    if (f == nullptr || f->file_spec().empty()) continue;
    const app::SourceSpec spec = app::SplitSourceSpec(f->file_spec());
    const auto it = std::find_if(closed.begin(), closed.end(),
                                 [&](const pack::LayerSource& l) { return IsLayer(l, spec.path, spec.layer); });
    if (it == closed.end()) continue;
    pack::LayerSource l = std::move(*it);
    closed.erase(it);
    l.name = f->Name();
    if (!WriteFeatureStyleJson(f->style(), &l.style_json).ok()) l.style_json.clear();
    open.push_back(std::move(l));
  }
  job_.layers = std::move(closed);
  job_.layers.insert(job_.layers.end(), std::make_move_iterator(open.begin()),
                     std::make_move_iterator(open.end()));
}

void PackBuilderModel::RefreshElevation() {
  if (!elevation_finder_) return;
  elevation_cover_ = elevation_finder_(job_.bounds);
  if (elevation_chosen_) return;
  const bool on = elevation_cover_.covered > 0;
  if (on != job_.include_elevation) {
    job_.include_elevation = on;
    dirty_ = true;
  }
}

void PackBuilderModel::SetIncludeElevation(bool on) {
  elevation_chosen_ = true;
  if (on == job_.include_elevation) return;
  job_.include_elevation = on;
  dirty_ = true;
  Changed();
}

namespace {

/// A share of the area as a whole percent; a part short of all or none is never shown as 0 or 100.
int Percent(double share) {
  const int n = static_cast<int>(std::lround(share * 100.0));
  if (share > 0 && share < 1) return std::clamp(n, 1, 99);
  return n;
}

}  // namespace

std::string PackBuilderModel::ElevationText() const {
  if (!elevation_finder_) return std::string();
  if (!job_.bounds.Valid()) return "Draw the area first";
  const PackElevationCover& c = elevation_cover_;
  if (c.covered <= 0) return "No elevation over the area";
  const char* what = c.lidar && c.dted ? "Lidar and DTED cover " : c.lidar ? "Lidar covers " : "DTED covers ";
  return what + std::to_string(Percent(c.covered)) + "% of the area";
}

std::string PackBuilderModel::DefaultText(const std::string& path) {
  if (path.empty()) return std::string();
  return "Peregrine default (" + fs::path(path).filename().string() + ")";
}

// MARK: Tides from NOAA

void PackBuilderModel::SetTidesNoaa(bool on) {
  if (on == job_.tides_noaa) return;
  job_.tides_noaa = on;
  dirty_ = true;
  Changed();
}

void PackBuilderModel::SetTidesStation(const std::string& id) {
  const size_t a = id.find_first_not_of(" \t");
  const size_t b = id.find_last_not_of(" \t");
  const std::string trimmed = a == std::string::npos ? std::string() : id.substr(a, b - a + 1);
  if (trimmed == job_.tides_station) return;
  job_.tides_station = trimmed;
  dirty_ = true;
  Changed();
}

void PackBuilderModel::SetTideOptions(pack::NoaaTideOptions options) {
  tide_options_ = std::move(options);
  // A new transport or cache may answer differently: look up again.
  tide_known_ = false;
  if (tide_lookup_) stale_tide_lookups_.push_back(std::move(tide_lookup_));
  Changed();
}

void PackBuilderModel::SetTideCacheFinder(TideCacheFinder finder) {
  tide_cache_finder_ = std::move(finder);
}

pack::NoaaTideOptions PackBuilderModel::EffectiveTideOptions() const {
  pack::NoaaTideOptions o = tide_options_;
  if (tide_cache_finder_) o.cache_dir = tide_cache_finder_();
  return o;
}

void PackBuilderModel::UpdateTideLookup() {
  if (!job_.tides_noaa || !job_.bounds.Valid() || !tide_options_.http) {
    if (tide_lookup_) stale_tide_lookups_.push_back(std::move(tide_lookup_));
    tide_known_ = false;
    tide_choice_.reset();
    return;
  }
  const pack::PackBounds& b = tide_lookup_ ? tide_lookup_->bounds() : tide_key_bounds_;
  const std::string& station = tide_lookup_ ? tide_lookup_->station() : tide_key_station_;
  const bool same = b.west == job_.bounds.west && b.south == job_.bounds.south &&
                    b.east == job_.bounds.east && b.north == job_.bounds.north &&
                    station == job_.tides_station;
  if (same && (tide_lookup_ || tide_known_)) return;
  if (tide_lookup_) stale_tide_lookups_.push_back(std::move(tide_lookup_));
  tide_known_ = false;
  tide_choice_.reset();
  tide_lookup_ = std::make_unique<TideStationLookup>(job_.bounds, job_.tides_station, EffectiveTideOptions());
}

bool PackBuilderModel::PollTideStation() {
  stale_tide_lookups_.erase(
      std::remove_if(stale_tide_lookups_.begin(), stale_tide_lookups_.end(),
                     [](const std::unique_ptr<TideStationLookup>& l) { return l->finished(); }),
      stale_tide_lookups_.end());
  if (!tide_lookup_ || !tide_lookup_->finished()) return false;
  tide_status_ = tide_lookup_->result();
  if (tide_status_.ok()) {
    tide_choice_ = tide_lookup_->choice();
  } else {
    tide_choice_.reset();
  }
  tide_key_bounds_ = tide_lookup_->bounds();
  tide_key_station_ = tide_lookup_->station();
  tide_known_ = true;
  tide_lookup_.reset();
  Changed();
  return true;
}

void PackBuilderModel::WaitTideStation() {
  if (tide_lookup_) tide_lookup_->Wait();
  PollTideStation();
}

std::string PackBuilderModel::TideStationText() const {
  if (!job_.tides_noaa || !job_.bounds.Valid()) return std::string();
  if (!tide_options_.http) return "No network transport: this build cannot reach NOAA.";
  if (tide_lookup_) return "Finding the NOAA tide station\u2026";
  if (!tide_known_) return std::string();
  if (!tide_status_.ok()) return tide_status_.message;
  char line[64];
  std::snprintf(line, sizeof line, ", %.1f km from the area's centre", tide_choice_->distance_km);
  return tide_choice_->station.name + " (" + tide_choice_->station.id + ")" + line;
}

std::vector<std::string> PackBuilderModel::Problems() const {
  std::vector<std::string> out;
  if (job_.name.empty()) out.push_back("Name the pack.");
  if (!job_.bounds.Valid()) out.push_back("Draw the area on the map or enter its bounds.");
  const bool catalog = job_.sources_mode == pack::SourcesMode::kCatalog;
  if (catalog) {
    if (!sources_.message.empty()) out.push_back(sources_.message);
  } else if (job_.tiles_source.empty()) {
    out.push_back("Choose the .mbtiles or .osm.pbf for the map tiles.");
  } else if (!fs::is_regular_file(job_.tiles_source)) {
    out.push_back("Tile source not found: " + job_.tiles_source);
  }
  // Tiles built from a pbf need tilemaker: at build time in manual mode, by Build Tiles in catalog mode.
  if (catalog ? NeedsTileBuild() : job_.TilesFromOsm()) {
    std::string binary;
    const Status found = pack::FindTilemaker(tilemaker(), &binary);
    if (!found.ok()) out.push_back(found.message);
    if (defaults_.tilemaker_config.empty() || defaults_.tilemaker_process.empty())
      out.push_back("The tilemaker config and profile are not installed with this app.");
  }
  if (!catalog) {
    if (job_.graph_sources.empty()) out.push_back("Choose an .osm.pbf or .fvroad for the road graph.");
    for (const std::string& g : job_.graph_sources)
      if (!fs::exists(g)) out.push_back("Road source not found: " + g);
  }
  for (const pack::LayerSource& l : job_.layers)
    if (!fs::is_regular_file(l.path)) out.push_back("Layer file not found: " + l.path);
  if (job_.tiles_min_zoom >= 0 && job_.tiles_max_zoom >= 0 && job_.tiles_min_zoom > job_.tiles_max_zoom)
    out.push_back("The lowest zoom is above the highest.");
  if (job_.tides_noaa && job_.bounds.Valid()) {
    if (!tide_options_.http) {
      out.push_back("Tides from NOAA need a network transport, which this build lacks.");
    } else if (tide_known_ && !tide_status_.ok() && tide_status_.code != kIoError) {
      // A failed request is left to the build, which asks again; a missing or far station is not.
      out.push_back(tide_status_.message);
    }
  }
  return out;
}

std::vector<std::string> PackBuilderModel::Warnings() const {
  std::vector<std::string> out;
  if (job_.sources_mode == pack::SourcesMode::kCatalog && !sources_.warning.empty())
    out.push_back(sources_.warning + " The pack may be empty there.");
  if (elevation_finder_ && job_.include_elevation && job_.bounds.Valid()) {
    const double covered = elevation_cover_.covered;
    if (covered <= 0) {
      out.push_back("No elevation covers the area; Include elevation in routes has no effect.");
    } else if (covered < 1) {
      out.push_back(std::to_string(Percent(1 - covered)) +
                    "% of the area has no elevation; heights there are interpolated.");
    }
  }
  const std::string light = StyleSetting(kOsmStyleKey, defaults_.style_light);
  if (!light.empty() && !fs::is_regular_file(light))
    out.push_back("Light map style not found: " + light + ". The shipped style is used instead.");
  const std::string dark = StyleSetting(kOsmStyleDarkKey, defaults_.style_dark);
  if (!dark.empty() && !fs::is_regular_file(dark))
    out.push_back("Dark map style not found: " + dark + ". The shipped style is used instead.");
  return out;
}

int64_t PackBuilderModel::EstimatedTiles() const {
  const int zmin = job_.tiles_min_zoom >= 0 ? job_.tiles_min_zoom : 0;
  const int zmax = job_.tiles_max_zoom >= 0 ? job_.tiles_max_zoom : 14;
  return EstimateTiles(job_.bounds, zmin, zmax);
}

std::string PackBuilderModel::EstimateText() const {
  if (!job_.bounds.Valid()) return std::string();
  // Thousands separators, as the dialog's other counts show them.
  std::string n = std::to_string(EstimatedTiles());
  for (int i = static_cast<int>(n.size()) - 3; i > 0; i -= 3) n.insert(static_cast<size_t>(i), ",");
  std::string text = "About " + n + " tiles at most";
  if (job_.TilesFromOsm()) text += ", built with tilemaker from the .osm.pbf";
  return text;
}

void PackBuilderModel::SetUserSettings(UserSettings* user) {
  user_ = user;
  Changed();
}

std::string PackBuilderModel::tilemaker() const {
  return user_ ? user_->Get(kPackTilemakerKey) : tilemaker_;
}

std::string PackBuilderModel::tilemaker_dir() const {
  return user_ ? user_->Get(kPackTilemakerDirKey) : tilemaker_dir_;
}

void PackBuilderModel::SetTilemaker(const std::string& path) {
  if (path == tilemaker()) return;
  if (!user_) {
    tilemaker_ = path;
  } else if (path.empty()) {
    user_->Erase(kPackTilemakerKey);
  } else {
    user_->Set(kPackTilemakerKey, path);
  }
  Changed();
}

void PackBuilderModel::SetTilemakerDir(const std::string& dir) {
  if (dir == tilemaker_dir()) return;
  if (!user_) {
    tilemaker_dir_ = dir;
  } else if (dir.empty()) {
    user_->Erase(kPackTilemakerDirKey);
  } else {
    user_->Set(kPackTilemakerDirKey, dir);
  }
  Changed();
}

Status PackBuilderModel::StartBuild(const std::string& out_dir, bool zip) {
  if (Building()) return Status::Error(kUnsupported, "a pack is already being built");
  const std::vector<std::string> problems = Problems();
  if (!problems.empty()) return Status::Error(kInvalidArg, problems.front());
  if (out_dir.empty()) return Status::Error(kInvalidArg, "choose where to write the pack");
  const std::string before = pack::PackJobToJson(job_);
  TakeAppState();
  if (pack::PackJobToJson(job_) != before) dirty_ = true;
  pack::PackBuildOptions options;
  options.zip = zip;
  options.builder = "Peregrine pack builder 1";
  options.tilemaker = tilemaker();
  options.tilemaker_dir = tilemaker_dir();
  options.tides = EffectiveTideOptions();
  build_ = std::make_unique<PackBuildJob>(job_, defaults_, out_dir, options);
  Changed();
  return Status::Ok();
}

void PackBuilderModel::CancelBuild() {
  if (build_) build_->Cancel();
}

bool PackBuilderModel::Building() const { return build_ && !build_->Progress().finished; }

int PackBuilderModel::AddListener(std::function<void()> fn) {
  listeners_.emplace_back(next_listener_, std::move(fn));
  return next_listener_++;
}

void PackBuilderModel::RemoveListener(int id) {
  listeners_.erase(std::remove_if(listeners_.begin(), listeners_.end(),
                                  [id](const auto& l) { return l.first == id; }),
                   listeners_.end());
}

// MARK: pippin.ini settings

bool PackBuilderModel::HasInput(const std::string& input) const {
  if (input.empty()) return true;
  if (input == "beach") return job_.graph_beach;
  if (input == "tides") return job_.tides_noaa || !job_.tides.empty();
  if (input == "graph") return !job_.graph_sources.empty();
  return false;
}

std::vector<std::string> PackBuilderModel::Profiles() const {
  const std::string& path = job_.rules.empty() ? defaults_.rules : job_.rules;
  if (path != profiles_path_) {
    profiles_path_ = path;
    profiles_.clear();
    if (!path.empty()) (void)pack::ReadRuleProfiles(path, &profiles_);
  }
  return profiles_;
}

std::optional<std::string> PackBuilderModel::BaseLiteral(const pack::IniKeySpec& spec) const {
  const auto derived = pack::JobDerivedIniValues(job_);
  auto it = derived.find(spec.key);
  if (it != derived.end()) {
    // The wind point is the area's centre; with no area yet there is nothing to show.
    if (spec.Section() == "wind" && !job_.bounds.Valid()) return std::nullopt;
    return it->second;
  }
  // An optional key's schema default is an example value; the pack leaves it unset.
  if (spec.optional) return std::nullopt;
  return spec.default_literal;
}

std::vector<PackSettingsPage> PackBuilderModel::SettingsPages() const {
  std::vector<PackSettingsPage> pages;
  for (const pack::IniPage& p : schema_.pages) {
    PackSettingsPage page;
    page.id = p.id;
    page.title = p.title;
    page.available = HasInput(p.requires_input);
    if (!page.available) {
      page.note = p.requires_input == "beach" ? "Needs a road graph with beach arcs."
                  : p.requires_input == "tides" ? "Needs a tide table."
                                                 : "Needs " + p.requires_input + ".";
    }
    pages.push_back(page);
  }
  return pages;
}

PackSetting PackBuilderModel::Setting(const std::string& key) const {
  PackSetting out;
  const pack::IniKeySpec* spec = schema_.Find(key);
  if (!spec || spec->tier != pack::IniTier::kPack) return out;
  out.spec = spec;
  auto ov = job_.ini_set.find(key);
  out.overridden = ov != job_.ini_set.end();
  const std::optional<std::string> literal = out.overridden ? std::optional<std::string>(ov->second)
                                                            : BaseLiteral(*spec);
  out.set = literal.has_value();
  out.text = literal ? pack::IniTextFromLiteral(*spec, *literal) : std::string();
  if (spec->choices_from == "rules.profiles") {
    for (const std::string& p : Profiles()) out.choices.push_back(pack::IniChoice{p, p, ""});
  } else {
    for (const pack::IniChoice& c : spec->choices) {
      if (!HasInput(c.requires_input)) continue;
      pack::IniChoice shown = c;
      shown.value = pack::IniTextFromLiteral(*spec, c.value);
      if (shown.label.empty()) shown.label = shown.value;
      out.choices.push_back(shown);
    }
    // A held value the job cannot use yet stays listed, so the control can show it.
    bool held = out.text.empty();
    for (const pack::IniChoice& c : out.choices) held = held || c.value == out.text;
    for (const pack::IniChoice& c : spec->choices) {
      if (held || pack::IniTextFromLiteral(*spec, c.value) != out.text) continue;
      pack::IniChoice shown = c;
      shown.value = out.text;
      shown.label = c.label.empty() ? out.text : c.label;
      if (c.requires_input == "graph") shown.label += " (needs a road graph)";
      out.choices.push_back(shown);
      held = true;
    }
  }
  return out;
}

std::vector<PackSetting> PackBuilderModel::Settings(const std::string& page) const {
  std::vector<PackSetting> out;
  for (const pack::IniKeySpec* spec : schema_.KeysOnPage(page)) out.push_back(Setting(spec->key));
  return out;
}

Status PackBuilderModel::SetSetting(const std::string& key, const std::string& text) {
  const PackSetting current = Setting(key);
  if (!current.spec) return Status::Error(kInvalidArg, key + " is not a pack setting");
  const pack::IniKeySpec& spec = *current.spec;
  const std::optional<std::string> base = BaseLiteral(spec);

  std::optional<std::string> literal;
  const bool blank = text.find_first_not_of(" \t") == std::string::npos;
  if (!(spec.optional && blank)) {
    std::string lit;
    Status st = pack::IniLiteralFromText(spec, text, &lit, Profiles());
    if (!st.ok()) return st;
    if (!current.choices.empty() && spec.choices_from.empty()) {
      const std::string shown = pack::IniTextFromLiteral(spec, lit);
      bool offered = false;
      for (const pack::IniChoice& c : current.choices) {
        offered = offered || (c.value == shown && HasInput(c.requires_input));
      }
      if (!offered) return Status::Error(kInvalidArg, key + ": not available for this pack");
    }
    literal = lit;
  }

  // The pack's own value needs no override; an unset optional key has none.
  const bool matches_base = literal ? base && pack::SameIniValue(spec, *literal, *base) : !base;
  auto it = job_.ini_set.find(key);
  if (matches_base) {
    if (it == job_.ini_set.end()) return Status::Ok();
    job_.ini_set.erase(it);
  } else {
    if (it != job_.ini_set.end() && it->second == *literal) return Status::Ok();
    job_.ini_set[key] = *literal;
  }
  dirty_ = true;
  Changed();
  return Status::Ok();
}

void PackBuilderModel::ResetSetting(const std::string& key) {
  if (job_.ini_set.erase(key) == 0) return;
  dirty_ = true;
  Changed();
}

void PackBuilderModel::Changed() {
  UpdateTideLookup();
  ++generation_;
  // A listener may remove itself.
  const auto copy = listeners_;
  for (const auto& l : copy) l.second();
}

// MARK: AoiOverlay

namespace {

/// The box's corners and edge midpoints on the surface, in `Part` order
/// W, E, S, N, SW, SE, NW, NE. False when a corner does not project.
bool Handles(const MapProjection& proj, const pack::PackBounds& b, double out[8][2]) {
  const double mlat = (b.south + b.north) / 2, mlon = (b.west + b.east) / 2;
  const GeoPoint pts[8] = {{mlat, b.west},    {mlat, b.east},    {b.south, mlon},
                           {b.north, mlon},   {b.south, b.west}, {b.south, b.east},
                           {b.north, b.west}, {b.north, b.east}};
  for (int i = 0; i < 8; ++i)
    if (!proj.GeoToSurface(pts[i], &out[i][0], &out[i][1]).ok()) return false;
  return true;
}

/// The box outline on the surface, each edge split so a curved projection still follows it.
std::vector<PixelPoint> Outline(const MapProjection& proj, const pack::PackBounds& b) {
  constexpr int kSteps = 16;
  std::vector<PixelPoint> ring;
  auto add = [&](double lat, double lon) {
    double x = 0, y = 0;
    if (proj.GeoToSurface({lat, lon}, &x, &y).ok())
      ring.push_back({static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y))});
  };
  for (int i = 0; i < kSteps; ++i) add(b.south, b.west + (b.east - b.west) * i / kSteps);
  for (int i = 0; i < kSteps; ++i) add(b.south + (b.north - b.south) * i / kSteps, b.east);
  for (int i = 0; i < kSteps; ++i) add(b.north, b.east - (b.east - b.west) * i / kSteps);
  for (int i = 0; i < kSteps; ++i) add(b.north - (b.north - b.south) * i / kSteps, b.west);
  return ring;
}

bool Inside(const std::vector<PixelPoint>& ring, double x, double y) {
  bool in = false;
  for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
    const double xi = ring[i].x, yi = ring[i].y, xj = ring[j].x, yj = ring[j].y;
    if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) in = !in;
  }
  return in;
}

}  // namespace

AoiOverlay::AoiOverlay(PackBuilderModel& model, OverlayManager& overlays)
    : Overlay("Pack Area"), model_(model), overlays_(overlays) {}

Status AoiOverlay::OnDraw(const MapProjection& proj, ICanvas& canvas) {
  if (!proj.Inset()) {
    proj_ = proj;
    have_proj_ = true;
  }
  const pack::PackBounds& b = model_.bounds();
  if (!b.Valid()) return Status::Ok();
  const std::vector<PixelPoint> ring = Outline(proj, b);
  if (ring.size() < 3) return Status::Ok();
  Brush fill;
  fill.color = FvColor{0x2f, 0x7d, 0xf6, 0x30};
  Pen pen;
  pen.color = FvColor{0x2f, 0x7d, 0xf6, 0xff};
  pen.width = 2;
  Status st = canvas.DrawPolyPolygon({ring}, &fill, &pen);
  if (!st.ok() || !focused_) return st;
  double h[8][2];
  if (!Handles(proj, b, h)) return Status::Ok();
  Brush white;
  white.color = FvColor{0xff, 0xff, 0xff, 0xff};
  Pen thin = pen;
  thin.width = 1;
  for (const auto& p : h) {
    const PixelRect r{static_cast<int>(std::lround(p[0])) - kHandlePx / 2,
                      static_cast<int>(std::lround(p[1])) - kHandlePx / 2, kHandlePx, kHandlePx};
    st = canvas.DrawRectangle(r, &white, &thin);
    if (!st.ok()) return st;
  }
  return Status::Ok();
}

AoiOverlay::Part AoiOverlay::PartAt(PixelPoint p) const {
  const pack::PackBounds& b = model_.bounds();
  if (!have_proj_ || !b.Valid()) return Part::kNew;
  double h[8][2];
  if (Handles(proj_, b, h)) {
    static const Part kOrder[8] = {Part::kW,  Part::kE,  Part::kS,  Part::kN,
                                   Part::kSW, Part::kSE, Part::kNW, Part::kNE};
    // Corners win over edges where a small box puts them within reach of each other.
    for (int i = 7; i >= 0; --i)
      if (std::fabs(h[i][0] - p.x) <= kHandlePx && std::fabs(h[i][1] - p.y) <= kHandlePx)
        return kOrder[i];
  }
  return Inside(Outline(proj_, b), p.x, p.y) ? Part::kMove : Part::kNew;
}

bool AoiOverlay::ToGeo(const MouseEvent& e, GeoPoint* g) const {
  return have_proj_ && proj_.SurfaceToGeo(e.x, e.y, g).ok();
}

bool AoiOverlay::OnMouseDown(const MouseEvent& e) {
  if (!focused_ || e.button != 0 || !have_proj_) return false;
  if (!ToGeo(e, &press_)) return false;
  drag_ = PartAt({e.x, e.y});
  origin_ = model_.bounds();
  overlays_.CaptureMouse(this);
  return true;
}

bool AoiOverlay::OnMouseMove(const MouseEvent& e) {
  if (drag_ == Part::kNone) return false;
  GeoPoint g;
  if (!ToGeo(e, &g)) return true;
  pack::PackBounds b = origin_;
  switch (drag_) {
    case Part::kNew:
      b = {press_.lon, press_.lat, g.lon, g.lat};
      break;
    case Part::kMove: {
      const double dlat = g.lat - press_.lat, dlon = g.lon - press_.lon;
      b = {origin_.west + dlon, origin_.south + dlat, origin_.east + dlon, origin_.north + dlat};
      break;
    }
    default:
      if (drag_ == Part::kW || drag_ == Part::kSW || drag_ == Part::kNW) b.west = g.lon;
      if (drag_ == Part::kE || drag_ == Part::kSE || drag_ == Part::kNE) b.east = g.lon;
      if (drag_ == Part::kS || drag_ == Part::kSW || drag_ == Part::kSE) b.south = g.lat;
      if (drag_ == Part::kN || drag_ == Part::kNW || drag_ == Part::kNE) b.north = g.lat;
      break;
  }
  model_.SetBounds(b);
  return true;
}

bool AoiOverlay::OnMouseUp(const MouseEvent& e) {
  if (drag_ == Part::kNone) return false;
  OnMouseMove(e);
  // A click outside the box draws nothing; the old box stays.
  if (drag_ == Part::kNew && !model_.bounds().Valid()) model_.SetBounds(origin_);
  drag_ = Part::kNone;
  if (overlays_.mouse_capture() == this) overlays_.ReleaseMouse();
  return true;
}

bool AoiOverlay::OnKeyDown(const KeyEvent& e) {
  if (e.key != Key::kEscape || drag_ == Part::kNone) return false;
  model_.SetBounds(origin_);
  drag_ = Part::kNone;
  if (overlays_.mouse_capture() == this) overlays_.ReleaseMouse();
  return true;
}

void AoiOverlay::ReleaseEditFocus() {
  if (drag_ != Part::kNone) {
    drag_ = Part::kNone;
    if (overlays_.mouse_capture() == this) overlays_.ReleaseMouse();
  }
  focused_ = false;
}

std::string AoiOverlay::EditHintAt(PixelPoint p) {
  if (!focused_) return std::string();
  switch (PartAt(p)) {
    case Part::kNew: return "Draw the pack area";
    case Part::kMove: return "Move the pack area";
    default: return "Resize the pack area";
  }
}

}  // namespace desk
}  // namespace fv
