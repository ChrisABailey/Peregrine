// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_points.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <memory>

#include "fvkit/feature/geojson.h"
#include "fvkit/feature/geopackage.h"
#include "fvkit/feature/layer.h"
#include "fvkit/feature/style.h"
#include "fvkit/overlay/point_overlay.h"

namespace fs = std::filesystem;

namespace fv {
namespace pack {

const std::vector<std::string>& DefaultPaletteIcons() {
  static const std::vector<std::string> kIcons = {
      "bicycle", "beach", "golf", "picnic-site", "slipway", "danger", "drinking-water", "shop",
      "viewpoint", "cafe", "restaurant", "fast-food", "bar", "ice-cream", "bakery", "grocery",
      "lodging", "parking", "toilet", "fuel", "bank", "hospital", "pharmacy", "veterinary",
      "police", "fire-station", "post", "park", "garden", "playground", "dog-park", "campsite",
      "swimming", "harbor", "ferry", "lighthouse", "water", "attraction", "information", "bus",
      "car", "marker", "star"};
  return kIcons;
}

namespace {

std::string Lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

/** Source field names tried, in order, for each pack field. */
const std::vector<std::pair<std::string, std::vector<std::string>>>& FieldAliases() {
  static const std::vector<std::pair<std::string, std::vector<std::string>>> kAliases = {
      {"name", {"name", "title", "label"}},
      {"phone", {"phone", "tel", "telephone"}},
      {"url", {"url", "website", "web", "link"}},
      {"remarks", {"remarks", "description", "notes", "note", "comment"}},
      {"category", {"category", "type", "class", "kind"}},
      {"icon", {"icon", "symbol"}},
  };
  return kAliases;
}

/** Pack field -> index into the source schema, -1 when absent. */
std::map<std::string, int> MapFields(const FeatureSchema& schema,
                                     const std::map<std::string, std::string>& overrides) {
  std::map<std::string, int> out;
  for (const auto& [key, aliases] : FieldAliases()) {
    int index = -1;
    auto ov = overrides.find(key);
    if (ov != overrides.end()) {
      index = schema.Find(ov->second);
    } else {
      for (const auto& alias : aliases) {
        for (size_t i = 0; i < schema.fields.size(); ++i) {
          if (Lower(schema.fields[i].name) == alias) {
            index = static_cast<int>(i);
            break;
          }
        }
        if (index >= 0) break;
      }
    }
    out[key] = index;
  }
  return out;
}

/** A field key from a source field name: lower case, runs of other characters as one '_'. */
std::string FieldKey(const std::string& name) {
  std::string key;
  for (char c : name) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (std::isalnum(u)) {
      key.push_back(static_cast<char>(std::tolower(u)));
    } else if (!key.empty() && key.back() != '_') {
      key.push_back('_');
    }
  }
  while (!key.empty() && key.back() == '_') key.pop_back();
  return key;
}

/** A label from a source field: its title, else the name with '_' as spaces and a capital first letter. */
std::string FieldLabel(const FieldDef& def) {
  if (!def.title.empty()) return def.title;
  std::string label = def.name;
  for (char& c : label) {
    if (c == '_') c = ' ';
  }
  if (!label.empty()) label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
  return label;
}

PointFieldType FieldTypeFor(const FieldDef& def) {
  if (def.role == FieldRole::kPhone) return PointFieldType::kPhone;
  if (def.role == FieldRole::kUrl) return PointFieldType::kUrl;
  switch (def.type) {
    case FieldType::kInteger:
    case FieldType::kReal: return PointFieldType::kNumber;
    case FieldType::kDate:
    case FieldType::kDateTime: return PointFieldType::kDate;
    default: return PointFieldType::kText;
  }
}

/**
 * Declares every source field that maps to no fixed column as an extra field
 * of `out`, in source order, and returns (source index, key) for each. A key
 * already declared (by an earlier source) keeps its first declaration; two
 * fields of this source with the same key get "_2", "_3" suffixes.
 */
std::vector<std::pair<int, std::string>> DeclareExtras(const FeatureSchema& schema,
                                                       const std::map<std::string, int>& mapped,
                                                       PointOverlay* out) {
  std::vector<std::pair<int, std::string>> extras;
  for (size_t i = 0; i < schema.fields.size(); ++i) {
    const FieldDef& def = schema.fields[i];
    if (def.type == FieldType::kBlob) continue;
    bool is_mapped = false;
    for (const auto& [key, index] : mapped) {
      if (index == static_cast<int>(i)) is_mapped = true;
    }
    if (is_mapped) continue;
    const std::string base = FieldKey(def.name);
    if (base.empty()) continue;
    // Two source names that reduce to one key ("Opening Hours", "opening_hours") stay apart.
    std::string key = base;
    for (int n = 2; std::any_of(extras.begin(), extras.end(),
                                [&key](const auto& e) { return e.second == key; });
         ++n) {
      key = base + "_" + std::to_string(n);
    }
    if (out->FindField(key) == nullptr) out->AddField({key, FieldLabel(def), FieldTypeFor(def)});
    extras.emplace_back(static_cast<int>(i), key);
  }
  return extras;
}

std::string Text(const Feature& f, int index) {
  if (index < 0 || static_cast<size_t>(index) >= f.values.size()) return {};
  return FeatureLabelText(f.values[static_cast<size_t>(index)]);
}

void CollectPositions(const Geometry& g, std::vector<GeoPoint>* out, bool* other) {
  switch (g.type) {
    case GeometryType::kPoint:
      if (!g.paths.empty() && !g.paths[0].empty()) out->push_back(g.paths[0][0].point());
      break;
    case GeometryType::kMultiPoint:
    case GeometryType::kGeometryCollection:
      for (const auto& part : g.parts) CollectPositions(part, out, other);
      break;
    case GeometryType::kGeometry:
      break;
    default:
      *other = true;
  }
}

/** Adds the features of one layer inside `box` to `out`. */
void AddLayer(const IFeatureLayer& layer, const FeatureStyle& style, const GeoRect& box,
              const std::map<std::string, std::string>& overrides, PointOverlay* out,
              PointsSourceReport* rep, Status* st) {
  std::vector<Feature> features;
  *st = layer.All(&features);
  if (!st->ok()) return;
  const FeatureSchema& schema = layer.Schema();
  const auto fields = MapFields(schema, overrides);
  const auto extras = DeclareExtras(schema, fields, out);
  const int style_field = style.field.empty() ? -1 : schema.Find(style.field);
  for (const Feature& f : features) {
    std::vector<GeoPoint> positions;
    bool other = false;
    CollectPositions(f.geometry, &positions, &other);
    if (other) ++rep->not_point;
    const FeatureSymbol& sym = style.SymbolFor(f, style_field);
    for (const GeoPoint& p : positions) {
      if (!box.Contains(p)) {
        ++rep->outside;
        continue;
      }
      MapPoint mp;
      mp.name = Text(f, fields.at("name"));
      mp.position = p;
      mp.shape = sym.marker == FeatureMarker::kSquare ? PointShape::kSquare : PointShape::kCircle;
      mp.size_px = kPackMarkerSizePx;
      mp.color = sym.marker_fill;
      mp.category = Text(f, fields.at("category"));
      mp.remarks = Text(f, fields.at("remarks"));
      mp.phone = Text(f, fields.at("phone"));
      mp.url = Text(f, fields.at("url"));
      for (const auto& [index, key] : extras) {
        std::string value = Text(f, index);
        if (!value.empty()) mp.extra[key] = std::move(value);
      }
      std::string icon = Text(f, fields.at("icon"));
      if (icon.empty()) icon = Lower(mp.category);
      if (const PointSymbol* s = out->FindSymbolByName(icon)) mp.symbol_id = s->id;
      out->AddPoint(std::move(mp));
      ++rep->written;
    }
  }
}

Status AddFvpoints(const PointSource& src, const GeoRect& box, PointOverlay* out,
                   PointsSourceReport* rep) {
  PointOverlay in;
  Status st = in.FileOpen(src.path);
  if (!st.ok()) return st;
  for (const PointField& field : in.fields()) {
    if (out->FindField(field.key) == nullptr) out->AddField(field);
  }
  for (const MapPoint& p : in.points()) {
    if (!box.Contains(p.position)) {
      ++rep->outside;
      continue;
    }
    MapPoint copy = p;
    copy.id = 0;
    copy.symbol_id = 0;
    if (p.symbol_id != 0) {
      if (const PointSymbol* s = in.FindSymbol(p.symbol_id)) {
        PointSymbol sym = *s;
        sym.id = 0;
        copy.symbol_id = out->AddSymbol(std::move(sym));
      }
    }
    out->AddPoint(std::move(copy));
    ++rep->written;
  }
  return Status::Ok();
}

Status AddGeoJson(const PointSource& src, const GeoRect& box, PointOverlay* out,
                  PointsSourceReport* rep) {
  std::shared_ptr<MemoryFeatureLayer> layer;
  std::string style_json;
  Status st = ReadGeoJsonFile(src.path, &layer, &style_json);
  if (!st.ok()) return st;
  FeatureStyle style;
  if (!style_json.empty()) ReadFeatureStyleJson(style_json, &style);
  AddLayer(*layer, style, box, src.fields, out, rep, &st);
  return st;
}

Status AddGeoPackage(const PointSource& src, const GeoRect& box, PointOverlay* out,
                     PointsSourceReport* rep) {
  std::shared_ptr<GeoPackage> gpkg;
  Status st = GeoPackage::Open(src.path, false, &gpkg);
  if (!st.ok()) return st;
  std::vector<GeoPackageLayerInfo> infos;
  st = gpkg->Layers(&infos);
  if (!st.ok()) return st;
  bool found = false;
  for (const auto& info : infos) {
    if (!src.layer.empty() && info.table != src.layer) continue;
    found = true;
    std::shared_ptr<GeoPackageFeatureLayer> layer;
    st = gpkg->OpenLayer(info.table, &layer);
    if (!st.ok()) return st;
    FeatureStyle style;
    std::string style_json;
    if (gpkg->ReadLayerStyle(info.table, &style_json).ok() && !style_json.empty()) {
      ReadFeatureStyleJson(style_json, &style);
    }
    AddLayer(*layer, style, box, src.fields, out, rep, &st);
    if (!st.ok()) return st;
  }
  if (!found && !src.layer.empty()) {
    return Status::Error(kNotFound, "no layer " + src.layer);
  }
  return Status::Ok();
}

}  // namespace

Status BuildPoints(const std::vector<PointSource>& sources, const PackBounds& bounds,
                   const std::string& palette_dir, const std::vector<std::string>& palette_icons,
                   const std::string& title, const std::string& dst, PointsReport* report) {
  PointsReport rep;
  PointOverlay out(title);
  const auto& icons = palette_icons.empty() ? DefaultPaletteIcons() : palette_icons;
  if (!palette_dir.empty()) {
    for (const auto& icon : icons) {
      const std::string path = (fs::path(palette_dir) / (icon + ".png")).string();
      if (!fs::is_regular_file(path) || !out.AddSymbolFromPngFile(path, icon).ok()) {
        rep.missing_icons.push_back(icon);
      }
    }
  }
  const GeoRect box = bounds.ToGeoRect();
  for (const auto& src : sources) {
    PointsSourceReport srep;
    srep.path = src.path;
    if (!fs::is_regular_file(src.path)) {
      return Status::Error(kNotFound, "no such points source: " + src.path);
    }
    const std::string ext = Lower(fs::path(src.path).extension().string());
    Status st;
    if (ext == ".fvpoints") {
      st = AddFvpoints(src, box, &out, &srep);
    } else if (ext == ".gpkg") {
      st = AddGeoPackage(src, box, &out, &srep);
    } else if (ext == ".geojson" || ext == ".json") {
      st = AddGeoJson(src, box, &out, &srep);
    } else {
      st = Status::Error(kUnsupported, "not a points source (.gpkg, .geojson, .fvpoints)");
    }
    if (!st.ok()) {
      st.message = src.path + ": " + st.message;
      return st;
    }
    rep.sources.push_back(srep);
  }
  std::error_code ec;
  fs::remove(dst, ec);
  Status st = out.FileSaveAs(dst, 0);
  if (!st.ok()) return st;
  rep.points = static_cast<int64_t>(out.points().size());
  rep.symbols = static_cast<int64_t>(out.symbols().size());
  if (report) *report = std::move(rep);
  return Status::Ok();
}

}  // namespace pack
}  // namespace fv
