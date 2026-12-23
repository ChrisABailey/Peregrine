// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_desk_vector_map.h — draws a DNC, ENC or OSM series as the base map.
///
/// One source and `VectorRenderer` per series and one style engine per
/// product (GeoSym, S-52, GL style), as PythonView keeps them. The engines
/// read `VectorMapConfig` when they are opened, so a changed configuration
/// takes effect after `Reset`.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "fv_view_ladder.h"
#include "fv_view_viewport.h"
#include "fvkit/app/shell.h"
#include "fvkit/geo.h"
#include "fvkit/vector/vector.h"  // FeatureDescription

namespace fv {
class Catalog;
class GeoSymStyleEngine;
class ICanvas;
class IVectorSource;
class OsmStyleEngine;
class S52StyleEngine;
class VectorRenderer;
struct MarinerSettings;

namespace desk {

/// The mariner's depth settings; an unset value keeps the product's own
/// default (DNC and ENC differ, see peregrine.ini.sample [mariner]).
struct MarinerOverrides {
  std::optional<double> safety_contour, shallow_contour, deep_contour, safety_depth;
  std::optional<bool> two_shades, shallow_pattern;

  void ApplyTo(MarinerSettings* m) const;
  bool operator==(const MarinerOverrides& o) const;
};

/// Where the vector products' assets are and how they are drawn. Settings
/// keys: `geosym.*`, `enc.*`, `osm.style`, `mariner.*`.
struct VectorMapConfig {
  std::string geosym_dir;  ///< holds SymAssign/ and Graphics/
  int geosym_brightness = 0, geosym_contrast = 0;  ///< -100..100
  std::string enc_dir;     ///< chartsymbols.xml and the S-57 catalogue CSVs
  bool enc_show_meta = false;
  std::string osm_style;   ///< MapLibre GL style sheet
  /// Bumped by `ReloadOsmStyle`; a base map whose style was parsed at an
  /// older value parses `osm_style` again at its next `Reset`.
  uint64_t osm_style_generation = 0;
  MarinerOverrides mariner;
};

/// The process-wide configuration, as Map ▸ Options last applied it.
/// The zoom a tiled base map was last drawn at: `style` is the fractional zoom
/// the style sheet is evaluated at, `tiles` the pyramid level read. They differ
/// by more than a step past the pyramid's maxzoom, where tiles are overzoomed.
struct TileZoom {
  double style = 0;
  int tiles = 0;
  bool operator==(const TileZoom& o) const { return style == o.style && tiles == o.tiles; }
};

/// "z13.6", or "z16.2 (tiles z14)" when the tiles are overzoomed.
std::string FormatTileZoom(const TileZoom& z);

VectorMapConfig CurrentVectorMapConfig();
/// Replaces the process-wide configuration. Thread-safe.
void SetVectorMapConfig(const VectorMapConfig& config);

/// Parses the configured `osm_style` from disk and, when it parses, bumps
/// `osm_style_generation` so base maps re-read it at their next `Reset`.
/// A file that does not parse changes nothing and its error is returned.
Status ReloadOsmStyle();

/// Opens the vector source of one OSM, ENC or VPF ladder product from its
/// catalog coverage rows. `enc_dir` is the S-52 library ENC cells are read with.
Status OpenVectorProductSource(const Catalog& catalog, const view::LadderProduct& product,
                               const std::string& enc_dir,
                               std::shared_ptr<IVectorSource>* out);

class VectorBaseMap {
 public:
  VectorBaseMap();
  ~VectorBaseMap();
  VectorBaseMap(const VectorBaseMap&) = delete;
  VectorBaseMap& operator=(const VectorBaseMap&) = delete;

  /// Whether `format` is a vector product: "vpf", "enc" or "osm".
  static bool CanDraw(const std::string& format);

  /// Drops every open source and style engine; the next render reopens them
  /// from `catalog` and the current `VectorMapConfig`. The parsed OSM style
  /// is kept while its path and `osm_style_generation` are unchanged; when
  /// only the generation changed and the file no longer parses, the previous
  /// style keeps drawing.
  void Reset(std::shared_ptr<Catalog> catalog);

  /// Clears `canvas` to the product's ground and draws `product` at `view`.
  /// A missing asset directory or style sheet is an error naming the
  /// settings key.
  Status Render(const view::Viewport& view, const view::LadderProduct& product,
                ICanvas& canvas);

  /// Enlarges the chart symbology by `scale` (1 = as designed): device
  /// resolution and symbol size both, as View ▸ Larger Chart Symbols sets it.
  void SetSymbolScale(double scale) { symbol_scale_ = scale > 0 ? scale : 1.0; }

  /// What the last `Render` drew under `p`, in that render's pixels: the
  /// topmost named feature's name, else the topmost feature's class (status
  /// only). Empty when nothing was drawn there.
  app::HintText HintAt(PixelPoint p);
  /// Every feature the last `Render` drew within `tolerance` pixels of `p`,
  /// topmost first, at most `max`; empty when nothing was drawn there.
  std::vector<FeatureDescription> FeaturesAt(PixelPoint p, double tolerance, size_t max);

  /// The zoom of the last `Render` when it drew a tile pyramid (OSM); none otherwise.
  std::optional<TileZoom> LastTileZoom() const { return last_tile_zoom_; }

 private:
  struct Series {
    std::shared_ptr<IVectorSource> source;
    std::unique_ptr<VectorRenderer> renderer;
  };

  Status OpenSeries(const view::LadderProduct& product, Series* out);
  Status OpenSource(const view::LadderProduct& product, std::shared_ptr<IVectorSource>* out);

  std::shared_ptr<Catalog> catalog_;
  VectorMapConfig config_;
  std::map<int64_t, Series> series_;
  Series* last_ = nullptr;  ///< the series the last Render drew; its pick index is current
  std::shared_ptr<GeoSymStyleEngine> geosym_;
  std::shared_ptr<S52StyleEngine> s52_;
  std::shared_ptr<OsmStyleEngine> osm_;
  std::string osm_path_;         ///< what `osm_` was parsed from
  uint64_t osm_generation_ = 0;  ///< `osm_style_generation` when `osm_` was parsed
  std::shared_ptr<OsmStyleEngine> osm_previous_;  ///< drawn if a reload fails to parse
  std::optional<double> osm_ref_lat_;
  double symbol_scale_ = 1.0;
  std::optional<TileZoom> last_tile_zoom_;
};

}  // namespace desk
}  // namespace fv
