// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// PPPackLayers.h — a pack's read-only feature layers (`[layers] files` in
/// `pippin.ini`), drawn above the base map and searched while switched on.
/// Plain C++, tested on the Mac by `fv_pippin_test`.
#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "fvkit/app/search.h"
#include "fvkit/geo.h"
#include "fvkit/overlay/feature_overlay.h"
#include "fvkit/overlay/overlay.h"

namespace fv {
class Settings;
}  // namespace fv

namespace pippin {

/// One pack layer in the overlay stack. Draws its `fv::FeatureOverlay` and
/// answers search only while visible; it offers no editing, hit-test or snap
/// capability, so the stack treats it as a picture plus a search provider.
class PackLayerOverlay : public fv::Overlay, public fv::app::SearchProvider {
 public:
  /// `file` is the pack-relative path from `layers.files`; the overlay takes
  /// the layer's `gpkg_contents.identifier` as its name.
  PackLayerOverlay(std::shared_ptr<fv::FeatureOverlay> features, std::string file,
                   bool hidden_by_default);

  /// Null while hidden: `SearchSession` ignores visibility, so a hidden layer
  /// leaves the search by having no provider.
  fv::app::SearchProvider* AsSearch() override { return IsVisible() ? this : nullptr; }
  fv::Status OnDraw(const fv::MapProjection& proj, fv::ICanvas& canvas) override;
  void Search(const fv::app::SearchQuery& q, const std::atomic<bool>& cancel,
              std::vector<fv::app::SearchResult>& out) override;

  const std::string& file() const { return file_; }
  bool hidden_by_default() const { return hidden_by_default_; }
  fv::FeatureOverlay& features() { return *features_; }

 private:
  std::shared_ptr<fv::FeatureOverlay> features_;
  std::string file_;
  bool hidden_by_default_;
};

/// A tapped layer feature, read-only, as an info sheet shows it.
struct LayerFeatureInfo {
  std::string layer;  ///< the layer's display name
  std::string title;  ///< `FeatureOverlay::FeatureTitle`
  fv::GeoPoint position;
  /// Non-empty fields in schema order: title, `FormatFieldValue` text (with
  /// the unit), and the URL a tap opens (tel:, mailto:, https:) or "".
  struct Field {
    std::string name;
    std::string value;
    std::string action_url;
  };
  std::vector<Field> fields;
};

/// The layers a pack lists, opened in file order.
class PackLayers {
 public:
  /// Opens every file `layers.files` names under `pack_root`; those named in
  /// `layers.hidden` start hidden. A file that does not open is logged and
  /// skipped. Data without the key has no layers.
  void Open(const std::string& pack_root, const fv::Settings& settings);

  const std::vector<std::shared_ptr<PackLayerOverlay>>& layers() const { return layers_; }
  bool empty() const { return layers_.empty(); }

  /// Applies the user's switches: a file in `off` is hidden, one in `on` is
  /// shown, any other keeps its `layers.hidden` default.
  void ApplyChoices(const std::set<std::string>& off, const std::set<std::string>& on);
  /// Shows or hides the layer from `file`; false when no layer has that file.
  bool SetVisible(const std::string& file, bool visible);

  /// The layer behind a search result's overlay, or null.
  const PackLayerOverlay* Find(const fv::Overlay* overlay) const;

  /// Device pixels per style pixel, passed to every layer.
  void SetDisplayScale(double scale);

  /// The topmost feature of a visible layer drawn within `tolerance_px` of
  /// `p`, in the surface pixels of each layer's last draw. Later layers draw
  /// on top and are asked first.
  std::optional<LayerFeatureInfo> FeatureAt(fv::PixelPoint p, double tolerance_px);

 private:
  std::vector<std::shared_ptr<PackLayerOverlay>> layers_;
};

}  // namespace pippin
