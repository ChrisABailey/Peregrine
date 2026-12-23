// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_desk_map_info.h"

#include <cstdio>

#include "fv_desk_desk.h"  // FormatScale

namespace fv {
namespace desk {

namespace {

/// A source titles an unnamed feature with its class or layer; that is not a name.
bool HasOwnName(const FeatureDescription& d) {
  return !d.title.empty() && d.title != d.class_name && d.title != d.layer_name;
}

}  // namespace

std::string MapInfoFeatureHeading(size_t index, const FeatureDescription& d) {
  const std::string& kind = !d.class_name.empty() ? d.class_name : d.layer_name;
  std::string head = std::to_string(index + 1) + ". ";
  if (HasOwnName(d)) {
    head += d.title;
    if (!kind.empty()) head += " (" + kind + ")";
  } else {
    head += !kind.empty() ? kind : (!d.title.empty() ? d.title : std::string("Feature"));
  }
  return head;
}

std::string MapInfoFrameHeading(size_t index, size_t count, const CoverageRow& row) {
  const size_t slash = row.path.find_last_of("/\\");
  const std::string name = slash == std::string::npos ? row.path : row.path.substr(slash + 1);
  if (count <= 1) return "Map frame: " + name;
  return "Map frame " + std::to_string(index + 1) + ": " + name;
}

std::string FormatByteSize(int64_t bytes) {
  if (bytes < 1024) return std::to_string(bytes) + (bytes == 1 ? " byte" : " bytes");
  static const char* const kUnits[] = {"KB", "MB", "GB", "TB"};
  double v = static_cast<double>(bytes) / 1024.0;
  size_t u = 0;
  while (v >= 1024.0 && u + 1 < sizeof kUnits / sizeof kUnits[0]) {
    v /= 1024.0;
    ++u;
  }
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.1f %s", v, kUnits[u]);
  return buf;
}

app::ItemInfoSheet MapInfoSheet(const MapInfoInputs& in) {
  app::ItemInfoSheet sheet;
  sheet.title = "Map";
  for (const FeatureDescription& d : in.features) {
    if (HasOwnName(d)) {
      sheet.title = d.title;
      break;
    }
  }
  auto add = [&sheet](const std::string& section, std::string key, std::string value) {
    sheet.rows.push_back(app::InfoRow{section, std::move(key), std::move(value)});
  };

  const std::string location = "Location";
  if (in.position) add(location, "Position", app::FormatInfoPosition(*in.position));
  if (!in.product.empty()) add(location, "Map", in.product);
  if (in.scale_denom > 0) add(location, "Scale", FormatScale(in.scale_denom));
  if (in.tile_zoom) add(location, "Tile zoom", FormatTileZoom(*in.tile_zoom));
  add(location, "Features here", std::to_string(in.features.size()));
  if (in.has_catalog) add(location, "Frames here", std::to_string(in.frames.size()));

  for (size_t i = 0; i < in.features.size(); ++i) {
    const FeatureDescription& d = in.features[i];
    const std::string section = MapInfoFeatureHeading(i, d);
    if (!d.layer_name.empty()) add(section, "Layer", d.layer_name);
    if (!d.class_name.empty() && d.class_name != d.layer_name) add(section, "Class", d.class_name);
    for (const FeatureAttribute& a : d.attributes) {
      std::string key = a.name.empty() || a.name == a.code ? a.code : a.name + " (" + a.code + ")";
      add(section, std::move(key), !a.display.empty() ? a.display : a.raw);
    }
    if (!d.source_note.empty()) add(section, "Source", d.source_note);
  }

  for (size_t i = 0; i < in.frames.size(); ++i) {
    const MapInfoFrame& f = in.frames[i];
    const CoverageRow& r = f.row;
    const std::string section = MapInfoFrameHeading(i, in.frames.size(), r);
    add(section, "File", r.path);
    if (!r.format.empty()) add(section, "Format", r.format);
    const std::string& series = !f.series_label.empty() ? f.series_label : r.series_key;
    if (!series.empty()) add(section, "Series", series);
    if (r.size_bytes > 0) add(section, "Size", FormatByteSize(r.size_bytes));
    // South-west corner to north-east corner.
    add(section, "Bounds", app::FormatInfoPosition(r.bounds.ll) + " to " +
                               app::FormatInfoPosition(r.bounds.ur));
    if (!r.source_path.empty() && r.source_path != r.path) add(section, "Source", r.source_path);
    if (!r.tile_status.empty()) add(section, "Tile status", r.tile_status);
    for (const FrameMetadataRow& m : f.metadata) add(section, m.key, m.value);
    if (!f.metadata_error.empty()) add(section, "Metadata", f.metadata_error);
  }
  return sheet;
}

}  // namespace desk
}  // namespace fv
