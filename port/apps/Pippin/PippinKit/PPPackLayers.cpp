// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "PPPackLayers.h"

#include <algorithm>
#include <cctype>

#include "fv_pack_layers.h"
#include "fvkit/feature/value_text.h"
#include "fvkit/log.h"
#include "fvkit/settings.h"

namespace pippin {

namespace {

std::string Lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

/// `field` with a role guessed from its name when the file gave it none, so a
/// plain GeoJSON "phone" or "website" column is still actionable.
fv::FieldDef WithGuessedRole(fv::FieldDef field) {
  if (field.role != fv::FieldRole::kNone) return field;
  const std::string n = Lower(field.name);
  if (n.find("phone") != std::string::npos || n == "tel" || n == "telephone")
    field.role = fv::FieldRole::kPhone;
  else if (n.find("email") != std::string::npos || n.find("e-mail") != std::string::npos)
    field.role = fv::FieldRole::kEmail;
  else if (n == "url" || n == "website" || n == "web" || n == "link" || n == "homepage")
    field.role = fv::FieldRole::kUrl;
  return field;
}

/// Where a feature's sheet says it is: a point's position, else the centre
/// of its envelope.
fv::GeoPoint Anchor(const fv::Geometry& g) {
  if (g.type == fv::GeometryType::kPoint && !g.paths.empty() && !g.paths[0].empty())
    return g.paths[0][0].point();
  fv::GeoRect box;
  if (!g.Envelope(&box)) return fv::GeoPoint{};
  return fv::GeoPoint{(box.ll.lat + box.ur.lat) / 2.0, (box.ll.lon + box.ur.lon) / 2.0};
}

}  // namespace

PackLayerOverlay::PackLayerOverlay(std::shared_ptr<fv::FeatureOverlay> features, std::string file,
                                   bool hidden_by_default)
    : fv::Overlay(features->layer() ? features->layer()->Name() : features->Name()),
      features_(std::move(features)),
      file_(std::move(file)),
      hidden_by_default_(hidden_by_default) {
  SetVisible(!hidden_by_default_);
}

fv::Status PackLayerOverlay::OnDraw(const fv::MapProjection& proj, fv::ICanvas& canvas) {
  return features_->OnDraw(proj, canvas);
}

void PackLayerOverlay::Search(const fv::app::SearchQuery& q, const std::atomic<bool>& cancel,
                              std::vector<fv::app::SearchResult>& out) {
  if (!IsVisible()) return;
  const size_t before = out.size();
  features_->Search(q, cancel, out);
  for (size_t i = before; i < out.size(); ++i) out[i].overlay = this;
}

void PackLayers::Open(const std::string& pack_root, const fv::Settings& settings) {
  layers_.clear();
  const std::vector<std::string> files =
      fv::pack::SplitLayerList(settings.GetString("layers.files", ""));
  const std::vector<std::string> hidden_list =
      fv::pack::SplitLayerList(settings.GetString("layers.hidden", ""));
  const std::set<std::string> hidden(hidden_list.begin(), hidden_list.end());
  for (const std::string& file : files) {
    auto features = std::make_shared<fv::FeatureOverlay>(file);
    const fv::Status s = features->FileOpen(pack_root + "/" + file);
    if (!s.ok() || !features->layer()) {
      FV_LOG_WARNING("pack layer " << file << " skipped: " << s.message);
      continue;
    }
    layers_.push_back(
        std::make_shared<PackLayerOverlay>(std::move(features), file, hidden.count(file) > 0));
  }
}

void PackLayers::ApplyChoices(const std::set<std::string>& off, const std::set<std::string>& on) {
  for (const auto& layer : layers_) {
    bool visible = !layer->hidden_by_default();
    if (on.count(layer->file())) visible = true;
    if (off.count(layer->file())) visible = false;
    layer->SetVisible(visible);
  }
}

bool PackLayers::SetVisible(const std::string& file, bool visible) {
  for (const auto& layer : layers_) {
    if (layer->file() != file) continue;
    layer->SetVisible(visible);
    return true;
  }
  return false;
}

const PackLayerOverlay* PackLayers::Find(const fv::Overlay* overlay) const {
  for (const auto& layer : layers_)
    if (layer.get() == overlay) return layer.get();
  return nullptr;
}

void PackLayers::SetDisplayScale(double scale) {
  for (const auto& layer : layers_) layer->features().SetDisplayScale(scale);
}

std::optional<LayerFeatureInfo> PackLayers::FeatureAt(fv::PixelPoint p, double tolerance_px) {
  for (auto it = layers_.rbegin(); it != layers_.rend(); ++it) {
    PackLayerOverlay& layer = **it;
    fv::FeatureOverlay& features = layer.features();
    if (!layer.IsVisible() || !features.has_projection()) continue;
    features.edit().SetPickTolerancePx(tolerance_px);
    const int64_t id = features.edit().FeatureAt(p);
    fv::Feature f;
    if (id == 0 || !features.layer()->Get(id, &f).ok()) continue;
    LayerFeatureInfo info;
    info.layer = layer.Name();
    info.title = features.FeatureTitle(f);
    info.position = Anchor(f.geometry);
    const fv::FeatureSchema& schema = features.layer()->Schema();
    for (size_t i = 0; i < schema.fields.size() && i < f.values.size(); ++i) {
      const fv::FieldDef field = WithGuessedRole(schema.fields[i]);
      std::string value = fv::FormatFieldValue(field, f.values[i]);
      if (value.empty()) continue;
      const std::string action = fv::FieldActionUrl(field, value);
      if (!field.unit.empty()) value += " " + field.unit;
      info.fields.push_back({field.DisplayTitle(), std::move(value), action});
    }
    return info;
  }
  return std::nullopt;
}

}  // namespace pippin
