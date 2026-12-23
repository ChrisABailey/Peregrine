// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_graph.h"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>

#include "dem_fixture.h"
#include "fvkit/formats/geotiff_dem.h"
#include "pack_test_util.h"

namespace fv {
namespace pack {
namespace {

namespace fs = std::filesystem;
using routing::RoadGraph;
using test::ScratchDir;

std::string Testdata(const std::string& rel) { return std::string(FV_REPO_ROOT) + "/testdata/" + rel; }

/** Downtown Atlanta, inside the lidar file and one DTED cell. */
PackBounds Downtown() { return PackBounds{-84.40, 33.74, -84.37, 33.77}; }

// The Kiawah extract with the pack's clip builds the graph build_region.py made
// from it, and a lidar folder that does not reach the area adds no heights.
TEST(PackGraph, KiawahMatchesTheRegionGraph) {
  const std::string pbf = Testdata("OSM/kiawah.osm.pbf");
  const std::string ref_path = Testdata("OSM/kiawah.fvroad");
  if (!fs::exists(pbf) || !fs::exists(ref_path)) GTEST_SKIP() << "no Kiawah extract";
  ScratchDir dir;
  PackGraphSpec spec;
  spec.osm = {pbf};
  spec.bounds = PackBounds{-80.17, 32.55, -79.97, 32.67};
  spec.beach = true;
  spec.elevation = {Testdata("lidar")};
  PackGraphReport rep;
  ASSERT_TRUE(BuildPackGraph(spec, dir / "k.fvroad", &rep).ok());

  RoadGraph ref;
  ASSERT_TRUE(RoadGraph::Load(ref_path, &ref).ok());
  EXPECT_EQ(rep.nodes, ref.node_count());
  EXPECT_EQ(rep.arcs, ref.arc_count());
  ASSERT_EQ(rep.sources.size(), 1u);
  EXPECT_TRUE(rep.sources[0].lidar);
  EXPECT_FALSE(rep.sources[0].used);
  EXPECT_FALSE(rep.has_elevation);
  EXPECT_EQ(rep.aoi_covered, 0.0);
}

// With lidar only, heights and climbs are those `fvgraph build --dem` gives:
// the raw lidar at its own post spacing, no ground filter.
TEST(PackGraph, LidarHeightsMatchFvgraph) {
  const std::string pbf = Testdata("OSM/atlanta.osm.pbf");
  const std::string lidar = Testdata("lidar");
  if (!fs::exists(pbf) || !fs::exists(lidar)) GTEST_SKIP() << "no Atlanta extract or lidar";
  ScratchDir dir;
  PackGraphSpec spec;
  spec.osm = {pbf};
  spec.bounds = Downtown();
  spec.elevation = {lidar};
  PackGraphReport rep;
  ASSERT_TRUE(BuildPackGraph(spec, dir / "a.fvroad", &rep).ok());
  EXPECT_TRUE(rep.has_elevation);
  EXPECT_EQ(rep.aoi_covered, 1.0);
  EXPECT_GT(rep.elevation.nodes_sampled, 1000);
  RoadGraph got;
  ASSERT_TRUE(RoadGraph::Load(dir / "a.fvroad", &got).ok());

  routing::RoadGraphBuildOptions opts;
  opts.clip = true;
  opts.clip_box = Downtown().ToGeoRect();
  RoadGraph want;
  ASSERT_TRUE(routing::BuildRoadGraph({pbf}, opts, &want, nullptr).ok());
  GeoTiffDemSource dem(lidar);
  const GeoRect b = want.bounds();
  double lat_deg = 0.0, lon_deg = 0.0;
  ASSERT_TRUE(dem.PostSpacing(GeoPoint{(b.ll.lat + b.ur.lat) / 2, (b.ll.lon + b.ur.lon) / 2},
                              &lat_deg, &lon_deg));
  routing::ElevationOptions eo;
  eo.sample_step_m = lat_deg * 111195.0;
  ASSERT_TRUE(routing::AddElevation(
                  [&dem](double lat, double lon, float* m) {
                    return dem.GetElevation(GeoPoint{lat, lon}, m).ok();
                  },
                  eo, &want, nullptr)
                  .ok());

  ASSERT_EQ(got.node_count(), want.node_count());
  ASSERT_EQ(got.arc_count(), want.arc_count());
  for (uint32_t n = 0; n < got.node_count(); ++n) {
    ASSERT_EQ(got.node_elevation_m(n), want.node_elevation_m(n)) << "node " << n;
  }
  for (uint32_t a = 0; a < got.arc_count(); ++a) {
    ASSERT_EQ(got.arc(a).climb_dm, want.arc(a).climb_dm) << "arc " << a;
    ASSERT_EQ(got.arc(a).descent_dm, want.arc(a).descent_dm) << "arc " << a;
  }
}

// Lidar over the west half of the area, a flat 1000 m no real ground has
// there; DTED under all of it, listed first. The west takes the lidar.
TEST(PackGraph, LidarWinsOverDtedWhereBothExist) {
  const std::string pbf = Testdata("OSM/atlanta.osm.pbf");
  const std::string dted = Testdata("dted");
  if (!fs::exists(pbf) || !fs::exists(dted)) GTEST_SKIP() << "no Atlanta extract or DTED";
  ScratchDir dir;
  fs::create_directories(dir / "lidar");
  const PackBounds area = Downtown();
  const double split = (area.west + area.east) / 2;
  test_dem::DemSpec s;
  s.width = 150;
  s.height = 300;
  s.scale = {(split - area.west) / s.width, (area.north - area.south) / s.height, 0.0};
  s.tiepoint = {0, 0, 0, area.west, area.north, 0};
  s.value = [](int, int) { return 1000.0; };
  test_dem::WriteDem(dir / "lidar/west.tif", s);

  PackGraphSpec spec;
  spec.osm = {pbf};
  spec.bounds = area;
  spec.elevation = {dted, dir / "lidar"};
  PackGraphReport rep;
  ASSERT_TRUE(BuildPackGraph(spec, dir / "m.fvroad", &rep).ok());
  ASSERT_EQ(rep.sources.size(), 2u);
  EXPECT_TRUE(rep.sources[0].lidar);
  EXPECT_FALSE(rep.sources[1].lidar);
  EXPECT_TRUE(rep.sources[0].used && rep.sources[1].used);
  EXPECT_NEAR(rep.sources[0].aoi_covered, 0.5, 0.02);
  EXPECT_EQ(rep.sources[1].aoi_covered, 1.0);
  EXPECT_EQ(rep.aoi_covered, 1.0);
  EXPECT_GT(rep.sources[0].samples, 0);
  EXPECT_GT(rep.sources[1].samples, 0);

  RoadGraph g;
  ASSERT_TRUE(RoadGraph::Load(dir / "m.fvroad", &g).ok());
  // Bridges are interpolated between their ends, so a few nodes near the
  // split carry blends; judge each side by the bulk of its nodes.
  int west = 0, west_lidar = 0, east = 0, east_dted = 0;
  const double margin = 0.002;
  for (uint32_t n = 0; n < g.node_count(); ++n) {
    const double lon = g.node(n).lon_e7 * 1e-7;
    const double e = g.node_elevation_m(n);
    if (lon < split - margin && lon > area.west + margin) {
      ++west;
      if (std::fabs(e - 1000.0) < 0.11) ++west_lidar;
    } else if (lon > split + margin) {
      ++east;
      if (e > 200.0 && e < 400.0) ++east_dted;
    }
  }
  ASSERT_GT(west, 100);
  ASSERT_GT(east, 100);
  EXPECT_GT(west_lidar, west * 95 / 100);
  EXPECT_GT(east_dted, east * 95 / 100);
}

}  // namespace
}  // namespace pack
}  // namespace fv
