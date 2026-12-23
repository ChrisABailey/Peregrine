// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_layers.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <memory>
#include <set>
#include <sstream>

#include "fvkit/feature/geojson.h"
#include "fvkit/feature/geopackage.h"
#include "fvkit/feature/layer.h"
#include "fvkit/feature/style.h"
#include "fvkit/settings.h"

namespace fs = std::filesystem;

namespace fv {
namespace pack {

namespace {

std::string Lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string Trim(const std::string& s) {
  const auto b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

/** Liang–Barsky: true when the segment from (x0, y0) to (x1, y1) meets the box, edges inclusive. */
bool SegmentMeetsBox(double x0, double y0, double x1, double y1, double xmin, double ymin,
                     double xmax, double ymax) {
  const double dx = x1 - x0, dy = y1 - y0;
  const double p[4] = {-dx, dx, -dy, dy};
  const double q[4] = {x0 - xmin, xmax - x0, y0 - ymin, ymax - y0};
  double t0 = 0.0, t1 = 1.0;
  for (int i = 0; i < 4; ++i) {
    if (p[i] == 0.0) {
      if (q[i] < 0.0) return false;
      continue;
    }
    const double r = q[i] / p[i];
    if (p[i] < 0.0) {
      if (r > t1) return false;
      t0 = std::max(t0, r);
    } else {
      if (r < t0) return false;
      t1 = std::min(t1, r);
    }
  }
  return true;
}

/** True when a vertex of `path` lies in `rect` or one of its segments meets it. */
bool PathMeetsRect(const Path& path, const GeoRect& rect) {
  if (path.size() == 1) return rect.Contains(path[0].point());
  for (size_t i = 1; i < path.size(); ++i) {
    if (SegmentMeetsBox(path[i - 1].lon, path[i - 1].lat, path[i].lon, path[i].lat, rect.ll.lon,
                        rect.ll.lat, rect.ur.lon, rect.ur.lat)) {
      return true;
    }
  }
  return false;
}

/** Even-odd ray cast of `p` against a closed ring. */
bool RingContains(const Path& ring, const GeoPoint& p) {
  bool inside = false;
  for (size_t i = 0, j = ring.empty() ? 0 : ring.size() - 1; i < ring.size(); j = i++) {
    const Position& a = ring[i];
    const Position& b = ring[j];
    if ((a.lat > p.lat) != (b.lat > p.lat) &&
        p.lon < (b.lon - a.lon) * (p.lat - a.lat) / (b.lat - a.lat) + a.lon) {
      inside = !inside;
    }
  }
  return inside;
}

/** The GeoJSON output's table name: the stem as an SQL identifier that is not reserved. */
std::string TableFromStem(const std::string& stem) {
  std::string t = stem;
  std::replace(t.begin(), t.end(), '-', '_');
  if (t.empty() || std::isdigit(static_cast<unsigned char>(t[0])) || t.rfind("gpkg", 0) == 0 ||
      t.rfind("rtree", 0) == 0) {
    t = "layer_" + t;
  }
  return t;
}

/** A file stem for display name `name` not yet in `taken` ("cafes", "cafes-2"), added to it. */
std::string TakeStem(const std::string& name, std::set<std::string>* taken) {
  const std::string base = SafeFileStem(name, "layer");
  std::string stem = base;
  for (int n = 2; taken->count(stem); ++n) stem = base + "-" + std::to_string(n);
  taken->insert(stem);
  return stem;
}

/** Everything one output layer needs from its source. */
struct LayerInput {
  const IFeatureLayer* layer = nullptr;
  std::string table;
  std::string name;
  std::string stem;
  std::string description;
  std::string style_json;  ///< empty: write the default style
};

/** Clips `in` to `rect` into `pack_dir/layers/<stem>.gpkg`. */
Status WriteLayer(const LayerInput& in, const GeoRect& rect, const std::string& pack_dir,
                  LayerReport* rep) {
  rep->name = in.name;
  rep->file = std::string(kLayersDir) + "/" + in.stem + ".gpkg";

  std::vector<Feature> candidates;
  Status st = in.layer->Query(rect, &candidates);
  if (!st.ok()) return st;
  std::vector<Feature> kept;
  for (Feature& f : candidates) {
    if (GeometryIntersectsRect(f.geometry, rect)) kept.push_back(std::move(f));
  }
  rep->kept = static_cast<int64_t>(kept.size());
  rep->dropped = static_cast<int64_t>(in.layer->Count()) - rep->kept;

  // Z and M only when every kept geometry has them, as GeoPackage::WriteLayer decides.
  GeoPackageLayerOptions options;
  options.identifier = in.name;
  options.description = in.description;
  bool all_z = !kept.empty(), all_m = !kept.empty();
  for (const Feature& f : kept) {
    all_z = all_z && f.geometry.has_z;
    all_m = all_m && f.geometry.has_m;
  }
  options.has_z = all_z;
  options.has_m = all_m;

  std::string style = in.style_json;
  rep->style_carried = !style.empty();
  if (style.empty()) {
    st = WriteFeatureStyleJson(FeatureStyle{}, &style);
    if (!st.ok()) return st;
  }

  const std::string path = (fs::path(pack_dir) / rep->file).string();
  std::shared_ptr<GeoPackage> out;
  st = GeoPackage::Create(path, &out);
  if (!st.ok()) return st;
  std::shared_ptr<GeoPackageFeatureLayer> layer;
  st = out->CreateLayer(in.table, in.layer->Schema(), options, &layer);
  if (!st.ok()) return st;
  for (Feature& f : kept) {
    if (!options.has_z) f.geometry.has_z = false;
    if (!options.has_m) f.geometry.has_m = false;
    st = layer->InsertWithId(f);
    if (!st.ok()) return st;
  }
  st = out->WriteLayerStyle(in.table, style);
  if (!st.ok()) return st;
  return out->Save();
}

Status AddGeoPackage(const LayerSource& src, const GeoRect& rect, const std::string& pack_dir,
                     std::set<std::string>* stems, std::vector<LayerReport>* reports) {
  std::shared_ptr<GeoPackage> gpkg;
  Status st = GeoPackage::Open(src.path, false, &gpkg);
  if (!st.ok()) return st;
  std::vector<GeoPackageLayerInfo> infos;
  st = gpkg->Layers(&infos);
  if (!st.ok()) return st;
  bool found = false;
  for (const auto& info : infos) {
    if (!src.table.empty() && info.table != src.table) continue;
    found = true;
    std::shared_ptr<GeoPackageFeatureLayer> layer;
    st = gpkg->OpenLayer(info.table, &layer);
    if (!st.ok()) return Status::Error(st.code, info.table + ": " + st.message);
    LayerInput in;
    in.layer = layer.get();
    in.table = info.table;
    in.name = src.name.empty() ? info.identifier : src.name;
    in.stem = TakeStem(in.name, stems);
    in.description = info.description;
    if (!src.style_json.empty()) {
      in.style_json = src.style_json;
    } else if (!gpkg->ReadLayerStyle(info.table, &in.style_json).ok()) {
      in.style_json.clear();
    }
    LayerReport rep;
    rep.source = src.path;
    rep.visible = src.visible;
    st = WriteLayer(in, rect, pack_dir, &rep);
    if (!st.ok()) return Status::Error(st.code, info.table + ": " + st.message);
    reports->push_back(std::move(rep));
  }
  if (!found) {
    return Status::Error(kNotFound, src.table.empty() ? std::string("holds no feature table")
                                                      : "no feature table " + src.table);
  }
  return Status::Ok();
}

Status AddGeoJson(const LayerSource& src, const GeoRect& rect, const std::string& pack_dir,
                  std::set<std::string>* stems, std::vector<LayerReport>* reports) {
  std::shared_ptr<MemoryFeatureLayer> layer;
  LayerInput in;
  Status st = ReadGeoJsonFile(src.path, &layer, &in.style_json);
  if (!st.ok()) return st;
  if (!src.style_json.empty()) in.style_json = src.style_json;
  in.layer = layer.get();
  in.name = src.name.empty() ? layer->Name() : src.name;
  in.stem = TakeStem(in.name, stems);
  in.table = TableFromStem(in.stem);
  LayerReport rep;
  rep.source = src.path;
  rep.visible = src.visible;
  st = WriteLayer(in, rect, pack_dir, &rep);
  if (!st.ok()) return st;
  reports->push_back(std::move(rep));
  return Status::Ok();
}

}  // namespace

bool GeometryIntersectsRect(const Geometry& g, const GeoRect& rect) {
  switch (g.type) {
    case GeometryType::kPoint:
      return !g.paths.empty() && !g.paths[0].empty() && rect.Contains(g.paths[0][0].point());
    case GeometryType::kLineString:
      return !g.paths.empty() && PathMeetsRect(g.paths[0], rect);
    case GeometryType::kPolygon: {
      if (g.paths.empty() || g.paths[0].empty()) return false;
      if (PathMeetsRect(g.paths[0], rect)) return true;
      // The ring stays clear of the rect, so the area holds all of it or none.
      return RingContains(g.paths[0], rect.ll);
    }
    case GeometryType::kMultiPoint:
    case GeometryType::kMultiLineString:
    case GeometryType::kMultiPolygon:
    case GeometryType::kGeometryCollection:
      for (const Geometry& part : g.parts) {
        if (GeometryIntersectsRect(part, rect)) return true;
      }
      return false;
    case GeometryType::kGeometry:
      return false;
  }
  return false;
}

Status BuildLayers(const std::vector<LayerSource>& sources, const PackBounds& bounds,
                   const std::string& pack_dir, std::vector<LayerReport>* report) {
  std::vector<LayerReport> reports;
  if (sources.empty()) {
    if (report) report->clear();
    return Status::Ok();
  }
  std::error_code ec;
  fs::create_directories(fs::path(pack_dir) / kLayersDir, ec);
  if (ec) return Status::Error(kIoError, "cannot create " + pack_dir + "/" + kLayersDir);
  const GeoRect rect = bounds.ToGeoRect();
  std::set<std::string> stems;
  for (const LayerSource& src : sources) {
    if (!fs::is_regular_file(src.path)) {
      return Status::Error(kNotFound, "no such layer source: " + src.path);
    }
    const std::string ext = Lower(fs::path(src.path).extension().string());
    Status st;
    if (ext == ".gpkg") {
      st = AddGeoPackage(src, rect, pack_dir, &stems, &reports);
    } else if (ext == ".geojson" || ext == ".json") {
      st = AddGeoJson(src, rect, pack_dir, &stems, &reports);
    } else {
      st = Status::Error(kUnsupported, "not a layer source (.gpkg, .geojson)");
    }
    if (!st.ok()) {
      st.message = src.path + ": " + st.message;
      return st;
    }
  }
  if (report) *report = std::move(reports);
  return Status::Ok();
}

std::vector<std::string> SplitLayerList(const std::string& value) {
  std::vector<std::string> out;
  std::stringstream ss(value);
  std::string item;
  while (std::getline(ss, item, ',')) {
    item = Trim(item);
    if (!item.empty()) out.push_back(item);
  }
  return out;
}

void CheckPackLayers(const std::string& pack_dir, const Settings& ini,
                     std::vector<std::string>* problems) {
  const std::vector<std::string> files = SplitLayerList(ini.GetString("layers.files", ""));
  for (const std::string& rel : files) {
    const fs::path full = fs::path(pack_dir) / rel;
    if (!fs::is_regular_file(full)) {
      problems->push_back("layers.files names " + rel + ", not in the pack");
      continue;
    }
    std::shared_ptr<GeoPackage> gpkg;
    std::vector<GeoPackageLayerInfo> infos;
    Status st = GeoPackage::Open(full.string(), false, &gpkg);
    if (st.ok()) st = gpkg->Layers(&infos);
    if (!st.ok()) {
      problems->push_back(rel + " is not a GeoPackage: " + st.message);
    } else if (infos.size() != 1) {
      problems->push_back(rel + " holds " + std::to_string(infos.size()) +
                          " feature tables; a layer file holds one");
    }
  }
  const std::set<std::string> listed(files.begin(), files.end());
  for (const std::string& rel : SplitLayerList(ini.GetString("layers.hidden", ""))) {
    if (!listed.count(rel)) problems->push_back("layers.hidden names " + rel + ", not in layers.files");
  }
}

}  // namespace pack
}  // namespace fv
