// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// The Map Info sheet built from a point's base-map features.

#include "fv_desk_map_info.h"

#include <gtest/gtest.h>

using fv::FeatureAttribute;
using fv::FeatureDescription;
using fv::desk::MapInfoInputs;
using fv::desk::MapInfoSheet;

namespace {

FeatureDescription Feature(std::string title, std::string klass, std::string layer,
                           std::vector<FeatureAttribute> attrs = {}) {
  FeatureDescription d;
  d.title = std::move(title);
  d.class_name = std::move(klass);
  d.layer_name = std::move(layer);
  d.attributes = std::move(attrs);
  d.source_note = "kiawah.mbtiles 14/4567/6543";
  return d;
}

/// The rows of `section`, as "key=value".
std::vector<std::string> Rows(const fv::app::ItemInfoSheet& s, const std::string& section) {
  std::vector<std::string> out;
  for (const fv::app::InfoRow& r : s.rows)
    if (r.section == section) out.push_back(r.key + "=" + r.value);
  return out;
}

}  // namespace

TEST(MapInfoSheet, LocationThenEachFeatureTopmostFirst) {
  MapInfoInputs in;
  in.position = fv::GeoPoint{32.6, -80.05};
  in.product = "osm kiawah";
  in.scale_denom = 12000;
  in.tile_zoom = fv::desk::TileZoom{15.2, 14};
  in.features.push_back(Feature("Kiawah Island Parkway", "road", "transportation",
                                {{"class", "class", "secondary", "secondary"},
                                 {"name:en", "English name", "Kiawah Island Pkwy", ""}}));
  in.features.push_back(Feature("grass", "grass", "landcover"));
  const fv::app::ItemInfoSheet s = MapInfoSheet(in);
  EXPECT_EQ(s.title, "Kiawah Island Parkway");
  ASSERT_FALSE(s.rows.empty());
  EXPECT_EQ(s.rows.front().section, "Location");
  const auto loc = Rows(s, "Location");
  EXPECT_EQ(loc.size(), 5u);
  EXPECT_EQ(loc[1], "Map=osm kiawah");
  EXPECT_EQ(loc[2], "Scale=1:12,000");
  EXPECT_EQ(loc[4], "Features here=2");

  const auto road = Rows(s, "1. Kiawah Island Parkway (road)");
  ASSERT_EQ(road.size(), 5u);
  EXPECT_EQ(road[0], "Layer=transportation");
  EXPECT_EQ(road[1], "Class=road");
  EXPECT_EQ(road[2], "class=secondary");
  // An aliased tag names both; an empty display falls back to the raw value.
  EXPECT_EQ(road[3], "English name (name:en)=Kiawah Island Pkwy");
  EXPECT_EQ(road[4], "Source=kiawah.mbtiles 14/4567/6543");

  // A feature titled with its own class is unnamed.
  const auto grass = Rows(s, "2. grass");
  ASSERT_EQ(grass.size(), 3u);
  EXPECT_EQ(grass[0], "Layer=landcover");
  EXPECT_EQ(grass[1], "Class=grass");
}

TEST(MapInfoSheet, NothingUnderThePointIsStillALocation) {
  MapInfoInputs in;
  in.product = "cadrg TPC";
  const fv::app::ItemInfoSheet s = MapInfoSheet(in);
  EXPECT_EQ(s.title, "Map");
  EXPECT_EQ(Rows(s, "Location"), (std::vector<std::string>{"Map=cadrg TPC", "Features here=0"}));
  EXPECT_EQ(s.rows.size(), 2u);
}

TEST(MapInfoSheet, SameNamedFeaturesGetTheirOwnSections) {
  MapInfoInputs in;
  in.features.push_back(Feature("water", "water", "water"));
  in.features.push_back(Feature("water", "water", "water"));
  const fv::app::ItemInfoSheet s = MapInfoSheet(in);
  EXPECT_EQ(Rows(s, "1. water").size(), 2u);  // Layer and Source
  EXPECT_EQ(Rows(s, "2. water").size(), 2u);
}

TEST(MapInfoSheet, FramesComeAfterLocationEachInItsOwnSection) {
  MapInfoInputs in;
  in.product = "dted DTED1";
  in.has_catalog = true;
  fv::desk::MapInfoFrame a;
  a.row.format = "dted";
  a.row.series_key = "DTED1";
  a.row.path = "/data/dted/w082/n30.dt1";
  a.row.bounds = fv::GeoRect{{30.0, -82.0}, {31.0, -81.0}};
  a.row.size_bytes = 2884802;
  a.row.source_path = a.row.path;  // same as the file: not repeated
  a.series_label = "DTED Level 1";
  a.metadata = {{"Producer", "US090078"}, {"Edition", "03"}};
  fv::desk::MapInfoFrame b;
  b.row.format = "osm";
  b.row.series_key = "kiawah";
  b.row.path = "/data/osm/kiawah.mbtiles";
  b.row.source_path = "/data/osm/kiawah.osm.pbf";
  b.row.tile_status = "stale";
  b.metadata_error = "cannot open /data/osm/kiawah.mbtiles";
  in.frames = {a, b};

  const fv::app::ItemInfoSheet s = MapInfoSheet(in);
  EXPECT_EQ(Rows(s, "Location"),
            (std::vector<std::string>{"Map=dted DTED1", "Features here=0", "Frames here=2"}));
  // Order: Location, then the frames; no road network rows.
  ASSERT_EQ(s.rows[3].section, "Map frame 1: n30.dt1");
  EXPECT_EQ(s.rows.back().section, "Map frame 2: kiawah.mbtiles");

  EXPECT_EQ(Rows(s, "Map frame 1: n30.dt1"),
            (std::vector<std::string>{
                "File=/data/dted/w082/n30.dt1", "Format=dted", "Series=DTED Level 1",
                "Size=2.8 MB",
                "Bounds=30.00000\xC2\xB0 N, 82.00000\xC2\xB0 W to 31.00000\xC2\xB0 N, "
                "81.00000\xC2\xB0 W",
                "Producer=US090078", "Edition=03"}));
  const auto osm = Rows(s, "Map frame 2: kiawah.mbtiles");
  ASSERT_EQ(osm.size(), 7u);
  EXPECT_EQ(osm[2], "Series=kiawah");  // no label: the series key
  EXPECT_EQ(osm[4], "Source=/data/osm/kiawah.osm.pbf");
  EXPECT_EQ(osm[5], "Tile status=stale");
  EXPECT_EQ(osm[6], "Metadata=cannot open /data/osm/kiawah.mbtiles");
}

TEST(MapInfoSheet, OneFrameIsNotNumberedAndNoCatalogShowsNoFrameCount) {
  fv::CoverageRow r;
  r.path = "C:\\maps\\00024023.gn1";
  EXPECT_EQ(fv::desk::MapInfoFrameHeading(0, 1, r), "Map frame: 00024023.gn1");
  EXPECT_EQ(fv::desk::MapInfoFrameHeading(2, 3, r), "Map frame 3: 00024023.gn1");
  MapInfoInputs in;
  EXPECT_EQ(Rows(MapInfoSheet(in), "Location"), (std::vector<std::string>{"Features here=0"}));
}

TEST(MapInfoSheet, ByteSizesReadAsPeopleWriteThem) {
  EXPECT_EQ(fv::desk::FormatByteSize(1), "1 byte");
  EXPECT_EQ(fv::desk::FormatByteSize(812), "812 bytes");
  EXPECT_EQ(fv::desk::FormatByteSize(1536), "1.5 KB");
  EXPECT_EQ(fv::desk::FormatByteSize(5LL * 1024 * 1024 * 1024), "5.0 GB");
}
