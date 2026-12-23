// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_desk_vector_map.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <set>
#include <vector>

#include "fv_desk_base_map.h"
#include "fv_enc_vector_source.h"
#include "fv_geosym_style.h"
#include "fv_osm_style.h"
#include "fv_osm_vector_source.h"
#include "fv_s52_style.h"
#include "fv_vpf_vector_source.h"
#include "fvkit/canvas/canvas.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/log.h"
#include "fvkit/vector/mariner.h"
#include "fvkit/vector/renderer.h"

namespace fv {
namespace desk {
namespace {

std::mutex g_config_mu;
VectorMapConfig g_config;

/// What a GL style's `px` is authored against (a CSS pixel).
constexpr double kStyleNominalDpi = 96.0;
/// The DPI at which an S-52 pen unit (0.32 mm) is one symbol pixel.
constexpr double kS52SymbolPixelDpi = 2540.0 / 32.0;
/// Fraction of the window kept styled beyond it, so a pan re-projects.
constexpr double kSceneMargin = 0.25;
/// Step of the OSM style's reference latitude; a finer one would rebuild
/// the retained scene on every pan.
constexpr double kOsmRefLatStep = 0.5;

}  // namespace

void MarinerOverrides::ApplyTo(MarinerSettings* m) const {
  if (safety_contour) m->safety_contour = *safety_contour;
  if (shallow_contour) m->shallow_contour = *shallow_contour;
  if (deep_contour) m->deep_contour = *deep_contour;
  if (safety_depth) m->safety_depth = *safety_depth;
  if (two_shades) m->two_shades = *two_shades;
  if (shallow_pattern) m->shallow_pattern = *shallow_pattern;
}

bool MarinerOverrides::operator==(const MarinerOverrides& o) const {
  return safety_contour == o.safety_contour && shallow_contour == o.shallow_contour &&
         deep_contour == o.deep_contour && safety_depth == o.safety_depth &&
         two_shades == o.two_shades && shallow_pattern == o.shallow_pattern;
}

VectorMapConfig CurrentVectorMapConfig() {
  std::lock_guard<std::mutex> lock(g_config_mu);
  return g_config;
}

void SetVectorMapConfig(const VectorMapConfig& config) {
  std::lock_guard<std::mutex> lock(g_config_mu);
  g_config = config;
}

namespace {

/// Parses `path` into a new engine, or returns an error naming `osm.style`.
Status LoadOsmStyle(const std::string& path, std::shared_ptr<OsmStyleEngine>* out) {
  if (path.empty())
    return Status::Error(kInvalidArg, "OpenStreetMap needs a style sheet (osm.style)");
  auto e = std::make_shared<OsmStyleEngine>();
  std::string detail;
  const Status s = e->LoadFile(path, &detail);
  if (!s.ok())
    return Status::Error(s.code, "osm.style " + path + ": " + (detail.empty() ? s.message : detail));
  *out = std::move(e);
  return Status::Ok();
}

}  // namespace

Status ReloadOsmStyle() {
  const std::string path = CurrentVectorMapConfig().osm_style;
  std::shared_ptr<OsmStyleEngine> parsed;
  const Status s = LoadOsmStyle(path, &parsed);
  if (!s.ok()) return s;
  std::lock_guard<std::mutex> lock(g_config_mu);
  ++g_config.osm_style_generation;
  return Status::Ok();
}

VectorBaseMap::VectorBaseMap() = default;
VectorBaseMap::~VectorBaseMap() = default;

bool VectorBaseMap::CanDraw(const std::string& format) {
  return format == "vpf" || format == "enc" || format == "osm";
}

void VectorBaseMap::Reset(std::shared_ptr<Catalog> catalog) {
  last_ = nullptr;
  series_.clear();
  geosym_.reset();
  s52_.reset();
  osm_ref_lat_.reset();
  catalog_ = std::move(catalog);
  config_ = CurrentVectorMapConfig();
  osm_previous_.reset();
  if (osm_ && (osm_path_ != config_.osm_style || osm_generation_ != config_.osm_style_generation)) {
    if (osm_path_ == config_.osm_style) osm_previous_ = std::move(osm_);
    osm_.reset();
  }
}

Status OpenVectorProductSource(const Catalog& catalog, const view::LadderProduct& product,
                               const std::string& enc_dir,
                               std::shared_ptr<IVectorSource>* out) {
  std::vector<CoverageRow> rows;
  Status s = catalog.SelectByGeoRect(GeoRect::World(), &rows, product.series_id);
  if (!s.ok()) return s;
  // A pbf whose tiles are not built yet has a row but nothing to draw.
  rows.erase(std::remove_if(rows.begin(), rows.end(),
                            [](const CoverageRow& r) { return r.tile_status == "missing"; }),
             rows.end());
  if (rows.empty())
    return Status::Error(kNotFound, "no coverage rows for " + product.series_key);

  if (product.format == "osm") {
    // One row is one .mbtiles pyramid.
    auto src = std::make_shared<OsmVectorSource>();
    s = src->Open(rows.front().path);
    *out = src;
  } else if (product.format == "enc") {
    // A series is a usage band: open exactly its cells, not their directory,
    // or a harbour chart draws over the general cells beneath it.
    std::set<std::string> cells;
    for (const CoverageRow& r : rows) cells.insert(r.path);
    auto src = std::make_shared<EncVectorSource>();
    s = src->OpenCells(std::vector<std::string>(cells.begin(), cells.end()), enc_dir);
    *out = src;
  } else {
    // A VPF locator is "<database root>|<library>|<tile>".
    const std::string& p = rows.front().path;
    const std::string root = p.substr(0, p.find('|'));
    auto src = std::make_shared<VpfVectorSource>();
    s = src->Open((std::filesystem::path(root) / product.series_key).string());
    *out = src;
  }
  return s;
}

Status VectorBaseMap::OpenSource(const view::LadderProduct& product,
                                 std::shared_ptr<IVectorSource>* out) {
  return OpenVectorProductSource(*catalog_, product, config_.enc_dir, out);
}

Status VectorBaseMap::OpenSeries(const view::LadderProduct& product, Series* out) {
  std::shared_ptr<IStyleEngine> style;
  if (product.format == "osm") {
    if (!osm_) {
      std::shared_ptr<OsmStyleEngine> e;
      const Status s = LoadOsmStyle(config_.osm_style, &e);
      if (s.ok()) {
        e->SetDrawLabels(!HostLabelFont().empty());
        osm_ = std::move(e);
      } else if (osm_previous_) {
        // A reloaded sheet that no longer parses: the last good one stays drawn.
        FV_LOG_WARNING(s.message);
        osm_ = std::move(osm_previous_);
      } else {
        return s;
      }
      osm_path_ = config_.osm_style;
      osm_generation_ = config_.osm_style_generation;
    }
    style = osm_;
  } else if (product.format == "enc") {
    if (!s52_) {
      if (config_.enc_dir.empty())
        return Status::Error(kInvalidArg, "ENC needs the S-52 library directory (enc.data_dir)");
      auto e = std::make_shared<S52StyleEngine>();
      const Status s = e->Open(config_.enc_dir);
      if (!s.ok()) return Status::Error(s.code, "enc.data_dir: " + s.message);
      e->SetShowMetaObjects(config_.enc_show_meta);
      config_.mariner.ApplyTo(&e->mutable_mariner());
      e->SetDrawLabels(!HostLabelFont().empty());
      s52_ = std::move(e);
    }
    style = s52_;
  } else {
    if (!geosym_) {
      if (config_.geosym_dir.empty())
        return Status::Error(kInvalidArg, "DNC needs the GeoSym directory (geosym.data_dir)");
      auto e = std::make_shared<GeoSymStyleEngine>();
      const Status s = e->Open(config_.geosym_dir, kGeoSymDnc);
      if (!s.ok()) return Status::Error(s.code, "geosym.data_dir: " + s.message);
      e->SetColorAdjust(config_.geosym_brightness, config_.geosym_contrast);
      config_.mariner.ApplyTo(&e->mutable_mariner());
      e->SetDrawLabels(!HostLabelFont().empty());
      geosym_ = std::move(e);
    }
    style = geosym_;
  }

  std::shared_ptr<IVectorSource> source;
  const Status s = OpenSource(product, &source);
  if (!s.ok()) return s;
  out->source = source;
  out->renderer = std::make_unique<VectorRenderer>(source, style);
  out->renderer->SetSceneMargin(kSceneMargin);
  return Status::Ok();
}

Status VectorBaseMap::Render(const view::Viewport& v, const view::LadderProduct& product,
                             ICanvas& canvas) {
  last_ = nullptr;
  last_tile_zoom_.reset();
  if (!catalog_ || !CanDraw(product.format)) return Status::Ok();
  auto it = series_.find(product.series_id);
  if (it == series_.end()) {
    Series opened;
    const Status s = OpenSeries(product, &opened);
    if (!s.ok()) return s;
    it = series_.emplace(product.series_id, std::move(opened)).first;
  }
  VectorRenderer& r = *it->second.renderer;
  const MapProjection& proj = v.Projection();

  FvColor ground{255, 255, 255, 255};  // a paper chart
  if (product.format == "osm") {
    // A GL style is authored in points: the source and the style take the
    // pitch per point, and the device DPI is the style's 96 per point.
    auto* src = static_cast<OsmVectorSource*>(it->second.source.get());
    src->SetDisplayMmPerPixel(v.MmPerPoint());
    osm_->SetDisplayMmPerPixel(v.MmPerPoint());
    const double lat = std::round(v.Center().lat / kOsmRefLatStep) * kOsmRefLatStep;
    if (osm_ref_lat_ != lat) {
      osm_->SetReferenceLatitude(lat);
      osm_ref_lat_ = lat;
    }
    r.SetDeviceDpi(kStyleNominalDpi * v.DisplayScale() * symbol_scale_);
    r.SetSymbolScale(symbol_scale_);
    osm_->background(proj.Scale(), &ground);
    ground.a = 255;
  } else {
    // Symbols and their labels are sized by the symbol scale alone, so the
    // display scale goes into it or they shrink on a Retina screen.
    const double symbols = symbol_scale_ * v.DisplayScale();
    if (product.format == "enc") {
      // S-52 pens on the symbols' own 0.32 mm grid, so lines keep the weight
      // S-52 gives them against the symbols whatever the screen's density.
      r.SetDeviceDpi(kS52SymbolPixelDpi * symbols);
    } else {
      // GeoSym line widths multiply the symbol scale and the DPI both, so the
      // display scale goes in once, through the symbol scale.
      r.SetDeviceDpi(25.4 / v.MmPerPoint() * symbol_scale_);
    }
    r.SetSymbolScale(symbols);
  }
  canvas.Clear(ground);
  last_ = &it->second;
  const Status s = r.Render(proj, &canvas);
  if (product.format == "osm") {
    const auto* src = static_cast<const OsmVectorSource*>(it->second.source.get());
    last_tile_zoom_ = TileZoom{osm_->ZoomForScale(proj.Scale()), src->last_query_zoom()};
  }
  return s;
}

std::string FormatTileZoom(const TileZoom& z) {
  char text[48];
  // Within half a step the tiles are the level the style asks for.
  if (std::fabs(z.style - z.tiles) <= 0.5)
    std::snprintf(text, sizeof text, "z%.1f", z.style);
  else
    std::snprintf(text, sizeof text, "z%.1f (tiles z%d)", z.style, z.tiles);
  return text;
}

app::HintText VectorBaseMap::HintAt(PixelPoint p) {
  app::HintText hint;
  if (last_ == nullptr || !last_->source) return hint;
  constexpr size_t kMaxDescribed = 8;
  const std::vector<PickHit> hits = last_->renderer->pick_index().HitTest(p.x, p.y);
  for (size_t i = 0; i < hits.size() && i < kMaxDescribed; ++i) {
    FeatureDescription d;
    if (!last_->source->Describe(hits[i].ref, &d).ok()) continue;
    const std::string& kind = !d.class_name.empty() ? d.class_name : d.layer_name;
    // A source titles an unnamed feature with its class; that is not a name.
    if (!d.title.empty() && d.title != d.class_name && d.title != d.layer_name) {
      hint.tool_tip = d.title;
      hint.status = kind.empty() ? d.title : d.title + " (" + kind + ")";
      return hint;
    }
    if (hint.status.empty()) hint.status = !d.title.empty() ? d.title : kind;
  }
  return hint;
}

std::vector<FeatureDescription> VectorBaseMap::FeaturesAt(PixelPoint p, double tolerance,
                                                         size_t max) {
  std::vector<FeatureDescription> out;
  if (last_ == nullptr || !last_->source) return out;
  for (const PickHit& hit : last_->renderer->pick_index().HitTest(p.x, p.y, tolerance)) {
    if (out.size() >= max) break;
    FeatureDescription d;
    if (last_->source->Describe(hit.ref, &d).ok()) out.push_back(std::move(d));
  }
  return out;
}

}  // namespace desk
}  // namespace fv
