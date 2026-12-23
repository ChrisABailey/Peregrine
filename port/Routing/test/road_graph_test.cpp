// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// Road graph build/format tests (O4).
//
// Two fixtures. A hand-written four-way loop with one one-way link, where
// every distance and every shape point is known by construction — that is
// where the directional assertions live (a round-trip hash proves nothing
// about which way an arc's geometry runs). Then the real Kiawah Island
// exports, for scale and for the tag cases synthetic data never has.

#include "fv_road_graph.h"

#include "fvkit/nav/road_snap.h"  // ProjectOntoSegment, for the brute-force oracle

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

using fv::routing::RoadClass;
using fv::routing::RoadGraph;
using fv::routing::RoadNode;

std::string TestDataDir() {
  const char* env = std::getenv("FVW_TESTDATA_DIR");
  return env != nullptr ? std::string(env) : std::string("TestData");
}

std::string KiawahPath(const char* name) {
  return (fs::path(TestDataDir()) / "OSM" / name).string();
}

// Every `map*.osm` export in TestData/OSM, sorted so the merge order is
// stable. ENUMERATED, NOT NAMED: the four exports this started as became three
// when the extract was refreshed, and a hard-coded `map-4.osm` then failed the
// whole suite with kNotFound rather than with anything about routing. The
// ledger's rule for a directory that a person refills — assert structure, not
// a count — applies to the input list as much as to the numbers.
std::vector<std::string> KiawahInputs() {
  std::vector<std::string> in;
  const fs::path dir = fs::path(TestDataDir()) / "OSM";
  std::error_code ec;
  for (const fs::directory_entry& e : fs::directory_iterator(dir, ec)) {
    const std::string name = e.path().filename().string();
    if (e.path().extension() == ".osm" && name.compare(0, 3, "map") == 0)
      in.push_back(e.path().string());
  }
  std::sort(in.begin(), in.end());
  return in;
}

// The Kiawah exports are map TEST DATA and are not in the repository, so a
// clone without them must SKIP these rather than fail them — the published
// tree's guarantee is that it builds and goes green with no map data at all.
// (`TestDataDir()` falls back to a relative "TestData", so in a working tree
// that has the data these still run with no environment set.)
#define SKIP_WITHOUT_KIAWAH()                                     \
  const std::vector<std::string> kiawah_inputs = KiawahInputs();  \
  if (kiawah_inputs.empty())                                      \
  GTEST_SKIP() << "no Kiawah OSM exports in " << TestDataDir() << "/OSM"


// Each test gets its own directory: ctest runs every test in its own process,
// and under ctest -j tests writing the same file name would clobber each other.
fs::path ScratchDir() {
  const ::testing::TestInfo* info =
      ::testing::UnitTest::GetInstance()->current_test_info();
  fs::path dir = fs::temp_directory_path() / "fv_routing_test" /
                 (std::string(info->test_suite_name()) + "." + info->name());
  fs::create_directories(dir);
  return dir;
}

// A closed loop of four junctions with two shape points on one side and a
// one-way link on another:
//
//   n1 --w1(n2,n6 interior)-- n3
//    |                         | w2, one-way n3 -> n4
//   n5 -------- w3 ---------- n4          (w4 closes n5 -> n1)
//
// Every coordinate is chosen so the two shape points are asymmetric: an arc
// walked the wrong way round yields them in the wrong order and the test
// catches it.
std::string LoopOsm() {
  return R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.7000000" lon="-80.0000000"/>
 <node id="2" lat="32.7000000" lon="-80.0030000"/>
 <node id="6" lat="32.7010000" lon="-80.0070000"/>
 <node id="3" lat="32.7000000" lon="-80.0100000"/>
 <node id="4" lat="32.7050000" lon="-80.0100000"/>
 <node id="5" lat="32.7050000" lon="-80.0000000"/>
 <way id="101">
  <nd ref="1"/><nd ref="2"/><nd ref="6"/><nd ref="3"/>
  <tag k="highway" v="residential"/><tag k="name" v="Loop Street"/>
 </way>
 <way id="102">
  <nd ref="3"/><nd ref="4"/>
  <tag k="highway" v="residential"/><tag k="oneway" v="yes"/>
  <tag k="name" v="One Way Lane"/><tag k="maxspeed" v="25 mph"/>
 </way>
 <way id="103">
  <nd ref="4"/><nd ref="5"/>
  <tag k="highway" v="residential"/>
 </way>
 <way id="104">
  <nd ref="5"/><nd ref="1"/>
  <tag k="highway" v="residential"/>
 </way>
</osm>
)";
}

std::string WriteLoopOsm() {
  const fs::path path = ScratchDir() / "loop.osm";
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << LoopOsm();
  out.close();
  return path.string();
}

// Finds the graph node carrying a given OSM node id.
std::string DowngradeToV2(const std::string& v3);
std::string ReadBytes(const fs::path& path);

uint32_t NodeForOsmId(const RoadGraph& g, int64_t osm_id) {
  for (uint32_t i = 0; i < g.node_count(); ++i) {
    if (g.node(i).osm_id == osm_id) return i;
  }
  ADD_FAILURE() << "no graph node for OSM id " << osm_id;
  return 0;
}

// The arc leaving `u` for `v`, or null.
const fv::routing::RoadArc* ArcBetween(const RoadGraph& g, uint32_t u, uint32_t v) {
  for (uint32_t a = g.arc_begin(u); a < g.arc_end(u); ++a) {
    if (g.arc(a).target == v) return &g.arc(a);
  }
  return nullptr;
}

TEST(RoadClassTable, MapsTagsAndSeparatesDriveableClasses) {
  EXPECT_EQ(fv::routing::RoadClassFromHighwayTag("motorway"), RoadClass::kMotorway);
  EXPECT_EQ(fv::routing::RoadClassFromHighwayTag("residential"), RoadClass::kResidential);
  EXPECT_EQ(fv::routing::RoadClassFromHighwayTag("footway"), RoadClass::kFootway);
  // `highway=road` is OSM's "someone saw a road here"; it is still a road.
  EXPECT_EQ(fv::routing::RoadClassFromHighwayTag("road"), RoadClass::kUnclassified);
  // Not a line anything travels along.
  EXPECT_EQ(fv::routing::RoadClassFromHighwayTag("bus_stop"), RoadClass::kNone);
  EXPECT_EQ(fv::routing::RoadClassFromHighwayTag(""), RoadClass::kNone);

  EXPECT_TRUE(fv::routing::IsDriveable(RoadClass::kResidential));
  EXPECT_FALSE(fv::routing::IsDriveable(RoadClass::kFootway));
  EXPECT_FALSE(fv::routing::IsDriveable(RoadClass::kSteps));
  EXPECT_FALSE(fv::routing::IsDriveable(RoadClass::kNone));

  EXPECT_GT(fv::routing::DefaultSpeedKph(RoadClass::kMotorway),
            fv::routing::DefaultSpeedKph(RoadClass::kResidential));
  EXPECT_STREQ(fv::routing::RoadClassName(RoadClass::kMotorwayLink), "motorway_link");
}

TEST(GreatCircle, KnownDistancesAndSymmetry) {
  // One degree of latitude is ~111.2 km on the WGS-84 mean sphere.
  EXPECT_NEAR(fv::routing::GreatCircleMeters(32.0, -80.0, 33.0, -80.0), 111195.0, 50.0);
  // A degree of longitude shrinks with the cosine of the latitude.
  EXPECT_NEAR(fv::routing::GreatCircleMeters(32.7, -80.0, 32.7, -79.0),
              111195.0 * std::cos(32.7 * M_PI / 180.0), 100.0);
  EXPECT_EQ(fv::routing::GreatCircleMeters(32.7, -80.0, 32.7, -80.0), 0.0);
  EXPECT_DOUBLE_EQ(fv::routing::GreatCircleMeters(32.0, -80.0, 33.0, -79.0),
                   fv::routing::GreatCircleMeters(33.0, -79.0, 32.0, -80.0));
}

TEST(RoadGraphBuild, NodesOnlyAtJunctionsShapePointsInBetween) {
  const std::string path = WriteLoopOsm();
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path}, {}, &g, &stats).code, fv::kOk);

  // n2 and n6 are used by one way each and are not way ends, so they are
  // shape points, not vertices. Four ways sharing four junctions = 4 edges.
  EXPECT_EQ(g.node_count(), 4u);
  EXPECT_EQ(stats.edges, 4);
  EXPECT_EQ(g.arc_count(), 8u);  // every edge is stored twice
  EXPECT_EQ(g.geometry_count(), 2u);
  EXPECT_EQ(stats.ways_kept, 4);
  EXPECT_EQ(stats.nodes_resolved, stats.nodes_needed);
  EXPECT_EQ(stats.edges_dropped_unresolved, 0);

  // Coordinates survive the trip through the int32 1e-7 fixed point.
  const uint32_t n1 = NodeForOsmId(g, 1);
  EXPECT_NEAR(g.location(n1).lat, 32.7, 1e-9);
  EXPECT_NEAR(g.location(n1).lon, -80.0, 1e-9);
}

TEST(RoadGraphBuild, ArcGeometryRunsFromOwnerToTarget) {
  const std::string path = WriteLoopOsm();
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path}, {}, &g, nullptr).code, fv::kOk);

  const uint32_t n1 = NodeForOsmId(g, 1);
  const uint32_t n3 = NodeForOsmId(g, 3);
  const fv::routing::RoadArc* forward = ArcBetween(g, n1, n3);
  const fv::routing::RoadArc* backward = ArcBetween(g, n3, n1);
  ASSERT_NE(forward, nullptr);
  ASSERT_NE(backward, nullptr);
  ASSERT_EQ(forward->geom_count, 2u);
  ASSERT_EQ(backward->geom_count, 2u);

  // Leaving n1 (lon -80.000) for n3 (lon -80.010), the shape points must come
  // out n2 (-80.003) then n6 (-80.007) — westward. The twin arc must yield
  // them the other way round. A shared golden hash cannot see this.
  EXPECT_NEAR(g.arc_point(*forward, 0).lon, -80.003, 1e-6);
  EXPECT_NEAR(g.arc_point(*forward, 1).lon, -80.007, 1e-6);
  EXPECT_NEAR(g.arc_point(*backward, 0).lon, -80.007, 1e-6);
  EXPECT_NEAR(g.arc_point(*backward, 1).lon, -80.003, 1e-6);
  // n6 is the one off the parallel; it must not be confused with n2.
  EXPECT_NEAR(g.arc_point(*forward, 1).lat, 32.701, 1e-6);
  EXPECT_NEAR(g.arc_point(*forward, 0).lat, 32.700, 1e-6);
}

TEST(RoadGraphBuild, OnewayFlagsAreMirroredAcrossTheTwinArcs) {
  const std::string path = WriteLoopOsm();
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path}, {}, &g, nullptr).code, fv::kOk);

  const uint32_t n3 = NodeForOsmId(g, 3);
  const uint32_t n4 = NodeForOsmId(g, 4);
  const fv::routing::RoadArc* out = ArcBetween(g, n3, n4);
  const fv::routing::RoadArc* in = ArcBetween(g, n4, n3);
  ASSERT_NE(out, nullptr);
  ASSERT_NE(in, nullptr);

  // Way 102 is `oneway=yes` and runs n3 -> n4.
  EXPECT_TRUE(out->forward());
  EXPECT_FALSE(out->backward());
  // The twin at n4 says the same fact the other way round: nothing may leave
  // n4 along it, but something may arrive.
  EXPECT_FALSE(in->forward());
  EXPECT_TRUE(in->backward());

  // A two-way edge sets both bits on both twins.
  const uint32_t n5 = NodeForOsmId(g, 5);
  const fv::routing::RoadArc* two_way = ArcBetween(g, n4, n5);
  ASSERT_NE(two_way, nullptr);
  EXPECT_TRUE(two_way->forward());
  EXPECT_TRUE(two_way->backward());
}

TEST(RoadGraphBuild, MaxSpeedInMilesPerHourIsConverted) {
  const std::string path = WriteLoopOsm();
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path}, {}, &g, nullptr).code, fv::kOk);

  const fv::routing::RoadArc* posted =
      ArcBetween(g, NodeForOsmId(g, 3), NodeForOsmId(g, 4));
  ASSERT_NE(posted, nullptr);
  EXPECT_EQ(posted->speed_kph, 40);  // 25 mph = 40.2 km/h

  // An unposted residential road falls back to the class default.
  const fv::routing::RoadArc* unposted =
      ArcBetween(g, NodeForOsmId(g, 4), NodeForOsmId(g, 5));
  ASSERT_NE(unposted, nullptr);
  EXPECT_EQ(unposted->speed_kph, fv::routing::DefaultSpeedKph(RoadClass::kResidential));
}

TEST(RoadGraphBuild, NamesAreInternedAndZeroMeansUnnamed) {
  const std::string path = WriteLoopOsm();
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path}, {}, &g, nullptr).code, fv::kOk);

  EXPECT_EQ(g.name(0), "");
  const fv::routing::RoadArc* named = ArcBetween(g, NodeForOsmId(g, 1), NodeForOsmId(g, 3));
  ASSERT_NE(named, nullptr);
  EXPECT_EQ(g.name(named->name), "Loop Street");

  const fv::routing::RoadArc* unnamed = ArcBetween(g, NodeForOsmId(g, 4), NodeForOsmId(g, 5));
  ASSERT_NE(unnamed, nullptr);
  EXPECT_EQ(unnamed->name, 0u);
}

TEST(RoadGraphBuild, EdgeLengthsFollowTheShapePoints) {
  const std::string path = WriteLoopOsm();
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path}, {}, &g, nullptr).code, fv::kOk);

  // n3 -> n4 is a straight 0.005 degrees of latitude.
  const fv::routing::RoadArc* straight =
      ArcBetween(g, NodeForOsmId(g, 3), NodeForOsmId(g, 4));
  ASSERT_NE(straight, nullptr);
  EXPECT_NEAR(straight->length_m, fv::routing::GreatCircleMeters(32.700, -80.01, 32.705, -80.01),
              1.0);

  // n1 -> n3 detours north through n6, so it must be LONGER than the chord.
  const fv::routing::RoadArc* bent = ArcBetween(g, NodeForOsmId(g, 1), NodeForOsmId(g, 3));
  ASSERT_NE(bent, nullptr);
  const double chord = fv::routing::GreatCircleMeters(32.700, -80.000, 32.700, -80.010);
  EXPECT_GT(bent->length_m, chord);
  EXPECT_LT(bent->length_m, chord * 1.5);
}

TEST(RoadGraphFormat, SaveLoadRoundTripsEverything) {
  const std::string osm = WriteLoopOsm();
  RoadGraph built;
  ASSERT_EQ(fv::routing::BuildRoadGraph({osm}, {}, &built, nullptr).code, fv::kOk);

  const fs::path out = ScratchDir() / "loop.fvroad";
  ASSERT_EQ(built.Save(out.string()).code, fv::kOk);

  RoadGraph loaded;
  ASSERT_EQ(RoadGraph::Load(out.string(), &loaded).code, fv::kOk);

  ASSERT_EQ(loaded.node_count(), built.node_count());
  ASSERT_EQ(loaded.arc_count(), built.arc_count());
  ASSERT_EQ(loaded.geometry_count(), built.geometry_count());
  for (uint32_t i = 0; i < built.node_count(); ++i) {
    EXPECT_EQ(loaded.node(i).osm_id, built.node(i).osm_id);
    EXPECT_EQ(loaded.node(i).lat_e7, built.node(i).lat_e7);
    EXPECT_EQ(loaded.node(i).lon_e7, built.node(i).lon_e7);
    EXPECT_EQ(loaded.arc_begin(i), built.arc_begin(i));
  }
  for (uint32_t a = 0; a < built.arc_count(); ++a) {
    EXPECT_EQ(loaded.arc(a).target, built.arc(a).target);
    EXPECT_EQ(loaded.arc(a).flags, built.arc(a).flags);
    EXPECT_EQ(loaded.arc(a).speed_kph, built.arc(a).speed_kph);
    EXPECT_EQ(loaded.arc(a).klass, built.arc(a).klass);
    EXPECT_FLOAT_EQ(loaded.arc(a).length_m, built.arc(a).length_m);
    EXPECT_EQ(loaded.name(loaded.arc(a).name), built.name(built.arc(a).name));
  }
  EXPECT_NEAR(loaded.bounds().ll.lat, built.bounds().ll.lat, 1e-9);
  EXPECT_NEAR(loaded.bounds().ur.lon, built.bounds().ur.lon, 1e-9);
}

TEST(RoadGraphFormat, RejectsGarbageAndTruncation) {
  const fs::path bad = ScratchDir() / "not-a-graph.fvroad";
  {
    std::ofstream out(bad, std::ios::binary | std::ios::trunc);
    out << "this is not a road graph at all, not even close";
  }
  RoadGraph g;
  EXPECT_EQ(RoadGraph::Load(bad.string(), &g).code, fv::kInvalidArg);

  // A valid header whose counts run past the end of the file must be
  // rejected before anything reserves memory on their say-so.
  const std::string osm = WriteLoopOsm();
  RoadGraph built;
  ASSERT_EQ(fv::routing::BuildRoadGraph({osm}, {}, &built, nullptr).code, fv::kOk);
  const fs::path good = ScratchDir() / "loop-trunc.fvroad";
  ASSERT_EQ(built.Save(good.string()).code, fv::kOk);
  const auto size = fs::file_size(good);
  fs::resize_file(good, size / 2);
  EXPECT_EQ(RoadGraph::Load(good.string(), &g).code, fv::kIoError);

  EXPECT_EQ(RoadGraph::Load((ScratchDir() / "absent.fvroad").string(), &g).code, fv::kIoError);
}

TEST(RoadGraphIndex, NearestNodeAgreesWithBruteForce) {
  SKIP_WITHOUT_KIAWAH();
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph(KiawahInputs(), {}, &g, nullptr).code, fv::kOk);
  ASSERT_GT(g.node_count(), 1000u);

  const fv::GeoRect b = g.bounds();
  int checked = 0;
  for (int i = 0; i < 40; ++i) {
    fv::GeoPoint p;
    p.lat = b.ll.lat + (b.ur.lat - b.ll.lat) * ((i * 7) % 40) / 40.0;
    p.lon = b.ll.lon + (b.ur.lon - b.ll.lon) * ((i * 13) % 40) / 40.0;

    double best = 1e18;
    uint32_t best_node = 0;
    for (uint32_t n = 0; n < g.node_count(); ++n) {
      const fv::GeoPoint q = g.location(n);
      const double d = fv::routing::GreatCircleMeters(p.lat, p.lon, q.lat, q.lon);
      if (d < best) { best = d; best_node = n; }
    }

    uint32_t got = 0;
    double got_m = 0.0;
    const bool found = g.NearestNode(p, 1e7, &got, &got_m);
    ASSERT_TRUE(found);
    // Ties are possible in principle; compare the distance, not the index.
    EXPECT_NEAR(got_m, best, 1e-6) << "at " << p.lat << "," << p.lon;
    EXPECT_EQ(got, best_node);
    ++checked;
  }
  EXPECT_EQ(checked, 40);
}

TEST(RoadGraphIndex, NearestNodeHonoursTheRadius) {
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({WriteLoopOsm()}, {}, &g, nullptr).code, fv::kOk);

  uint32_t node = 0;
  double meters = 0.0;
  // A point ~200 km away is inside no sensible snap radius.
  EXPECT_FALSE(g.NearestNode(fv::GeoPoint{34.5, -80.0}, 500.0, &node, &meters));
  // Right on top of n1.
  ASSERT_TRUE(g.NearestNode(fv::GeoPoint{32.7000, -80.0000}, 50.0, &node, &meters));
  EXPECT_EQ(g.node(node).osm_id, 1);
  EXPECT_LT(meters, 1.0);
}

// --- point-to-segment snapping (§1d) ---------------------------------------

TEST(RoadGraphArcSnap, SnapsToTheRoadBesideYouAndNotToItsFarEndpoints) {
  RoadGraph g;
  ASSERT_TRUE(fv::routing::BuildRoadGraph({WriteLoopOsm()}, {}, &g).ok());

  // Twenty metres north of way 103's midpoint, which runs due west along
  // 32.705 from n5 to n4. Both of its endpoints are most of a kilometre away,
  // which is exactly the case §1d is about: standing ON a road and being
  // attached to a junction nowhere near it.
  const fv::GeoPoint p{32.7052, -80.0050};

  uint32_t node = 0;
  double node_m = 0.0;
  ASSERT_TRUE(g.NearestNode(p, 2000.0, &node, &node_m));
  EXPECT_GT(node_m, 400.0);

  RoadGraph::ArcSnap snap;
  ASSERT_TRUE(g.NearestArcPoint(p, 2000.0, &snap));
  EXPECT_LT(snap.distance_m, 30.0);
  EXPECT_FALSE(snap.at_node());
  // Halfway along, whichever end the arc happens to be stored at.
  EXPECT_NEAR(snap.t(), 0.5, 0.02);
  EXPECT_NEAR(snap.point.lat, 32.7050, 1e-4);
  EXPECT_NEAR(snap.point.lon, -80.0050, 1e-4);

  const uint32_t n4 = NodeForOsmId(g, 4), n5 = NodeForOsmId(g, 5);
  EXPECT_TRUE((snap.from == n4 && snap.to == n5) || (snap.from == n5 && snap.to == n4));
  EXPECT_EQ(g.ArcSource(snap.arc), snap.from);
  EXPECT_EQ(g.arc(snap.arc).target, snap.to);
}

TEST(RoadGraphArcSnap, AgreesWithBruteForceOverTheWholeShape) {
  SKIP_WITHOUT_KIAWAH();
  RoadGraph g;
  ASSERT_TRUE(fv::routing::BuildRoadGraph(kiawah_inputs, {}, &g).ok());
  ASSERT_GT(g.arc_count(), 0u);

  // Every arc's shape, walked the slow way. The graph indexes one arc per
  // undirected road; the twin is the same tarmac, so a brute force over ALL
  // arcs can legitimately name the other one — the DISTANCE is what has to
  // agree, and it is compared to a millimetre.
  auto brute = [&g](const fv::GeoPoint& p) {
    double best = std::numeric_limits<double>::infinity();
    std::vector<fv::GeoPoint> shape;
    for (uint32_t a = 0; a < g.arc_count(); ++a) {
      shape.clear();
      g.ArcShape(a, &shape);
      for (size_t i = 0; i + 1 < shape.size(); ++i) {
        fv::SegmentProjection sp;
        fv::ProjectOntoSegment(p, shape[i], shape[i + 1], &sp);
        best = std::min(best, sp.distance_m);
      }
    }
    return best;
  };

  const fv::GeoRect b = g.bounds();
  uint32_t seed = 987654321u;
  auto rnd = [&seed]() {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) / 16777216.0;
  };
  int checked = 0;
  for (int i = 0; i < 60; ++i) {
    const fv::GeoPoint p{b.ll.lat + rnd() * (b.ur.lat - b.ll.lat),
                         b.ll.lon + rnd() * (b.ur.lon - b.ll.lon)};
    const double want = brute(p);
    RoadGraph::ArcSnap snap;
    const bool got = g.NearestArcPoint(p, 1500.0, &snap);
    if (want > 1500.0) {
      EXPECT_FALSE(got) << "point " << i << " has no road within 1500 m";
      continue;
    }
    ASSERT_TRUE(got) << "point " << i << " should have found a road at " << want;
    EXPECT_NEAR(snap.distance_m, want, 1e-3) << "point " << i;
    // The projected point really is `along_m` along the arc it names.
    std::vector<fv::GeoPoint> shape;
    g.ArcShape(snap.arc, &shape);
    ASSERT_GE(shape.size(), 2u);
    EXPECT_NEAR(fv::routing::GreatCircleMeters(shape.front().lat, shape.front().lon,
                                               snap.point.lat, snap.point.lon),
                snap.along_m, snap.along_m + 1.0);
    EXPECT_GE(snap.along_m, -1e-6);
    EXPECT_LE(snap.along_m, snap.length_m + 1e-6);
    ++checked;
  }
  EXPECT_GT(checked, 0);
}

TEST(RoadGraphArcSnap, TheFilterWidensPastARoadItRefuses) {
  RoadGraph g;
  ASSERT_TRUE(fv::routing::BuildRoadGraph({WriteLoopOsm()}, {}, &g).ok());
  const fv::GeoPoint p{32.7052, -80.0050};

  RoadGraph::ArcSnap open;
  ASSERT_TRUE(g.NearestArcPoint(p, 2000.0, &open));

  // Refuse the road it would have picked. The answer must be a DIFFERENT road
  // that is further away, not nothing and not the refused one clamped.
  const uint32_t refused = open.arc;
  const uint32_t twin = g.ArcBetween(open.to, open.from);
  RoadGraph::ArcSnap other;
  ASSERT_TRUE(g.NearestArcPoint(p, 2000.0, &other,
                                [&](const fv::routing::RoadArc& a) {
                                  const uint32_t idx =
                                      static_cast<uint32_t>(&a - &g.arc(0));
                                  return idx != refused && idx != twin;
                                }));
  EXPECT_NE(other.arc, refused);
  EXPECT_GT(other.distance_m, open.distance_m);

  // And a filter that refuses everything says so rather than falling back.
  EXPECT_FALSE(g.NearestArcPoint(p, 2000.0, &other,
                                 [](const fv::routing::RoadArc&) { return false; }));
}

TEST(RoadGraphArcSnap, APointOffTheEndOfARoadLandsOnItsEndpoint) {
  RoadGraph g;
  ASSERT_TRUE(fv::routing::BuildRoadGraph({WriteLoopOsm()}, {}, &g).ok());

  // Due south of n1, which is a corner of the loop: every road runs away from
  // it, so the projection clamps to the node and says so.
  const uint32_t n1 = NodeForOsmId(g, 1);
  const fv::GeoPoint here = g.location(n1);
  const fv::GeoPoint p{here.lat - 0.0002, here.lon};

  RoadGraph::ArcSnap snap;
  ASSERT_TRUE(g.NearestArcPoint(p, 500.0, &snap));
  EXPECT_TRUE(snap.at_node());
  EXPECT_TRUE(snap.from == n1 || snap.to == n1);
  EXPECT_NEAR(snap.point.lat, here.lat, 1e-7);
  EXPECT_NEAR(snap.point.lon, here.lon, 1e-7);
}

TEST(RoadGraphArcSnap, TheRadiusIsHonouredAndAnEmptyGraphAnswersNothing) {
  RoadGraph g;
  ASSERT_TRUE(fv::routing::BuildRoadGraph({WriteLoopOsm()}, {}, &g).ok());
  const fv::GeoPoint far{32.9000, -80.0050};  // ~21 km north of the loop
  RoadGraph::ArcSnap snap;
  EXPECT_FALSE(g.NearestArcPoint(far, 500.0, &snap));
  EXPECT_TRUE(g.NearestArcPoint(far, 30000.0, &snap));

  RoadGraph empty;
  empty.Finalize();
  EXPECT_FALSE(empty.NearestArcPoint(fv::GeoPoint{0.0, 0.0}, 1000.0, &snap));
}

TEST(RoadGraphArcSnap, SurvivesTheSaveLoadRoundTrip) {
  RoadGraph built;
  ASSERT_TRUE(fv::routing::BuildRoadGraph({WriteLoopOsm()}, {}, &built).ok());
  const fs::path path = ScratchDir() / "arcsnap.fvroad";
  ASSERT_TRUE(built.Save(path.string()).ok());
  RoadGraph loaded;
  ASSERT_TRUE(RoadGraph::Load(path.string(), &loaded).ok());

  // The index is derived in Finalize, so a loaded graph has to have it —
  // nothing about it is in the file.
  const fv::GeoPoint p{32.7052, -80.0050};
  RoadGraph::ArcSnap a, b;
  ASSERT_TRUE(built.NearestArcPoint(p, 2000.0, &a));
  ASSERT_TRUE(loaded.NearestArcPoint(p, 2000.0, &b));
  EXPECT_EQ(a.arc, b.arc);
  EXPECT_NEAR(a.distance_m, b.distance_m, 1e-9);
  EXPECT_NEAR(a.along_m, b.along_m, 1e-9);
}

TEST(RoadGraphBuild, MergesInputsOnSharedNodeIds) {
  SKIP_WITHOUT_KIAWAH();
  RoadGraph one;
  const std::string& first = kiawah_inputs.front();
  ASSERT_EQ(fv::routing::BuildRoadGraph({first}, {}, &one, nullptr).code, fv::kOk);

  // The load-bearing property: identity is the OSM node ID, not the file. The
  // same export listed twice must produce exactly the same graph, not two
  // copies of it. (The four exports do overlap — the API returns a way that
  // crosses the bbox in full — so this is not a hypothetical.)
  RoadGraph twice;
  ASSERT_EQ(
      fv::routing::BuildRoadGraph({first, first}, {}, &twice, nullptr)
          .code,
      fv::kOk);
  EXPECT_EQ(twice.node_count(), one.node_count());
  EXPECT_EQ(twice.arc_count(), one.arc_count());
  EXPECT_EQ(twice.geometry_count(), one.geometry_count());

  RoadGraph all;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph(KiawahInputs(), {}, &all, &stats).code, fv::kOk);
  EXPECT_GT(all.node_count(), one.node_count());

  // Structure, not a pinned total (the ledger's whole-directory rule).
  EXPECT_EQ(all.arc_count(), 2 * static_cast<uint32_t>(stats.edges));
  EXPECT_GT(stats.ways_kept, 500);
  EXPECT_EQ(stats.nodes_resolved, stats.nodes_needed);

  // Every arc index the router will dereference must be in range.
  for (uint32_t n = 0; n < all.node_count(); ++n) {
    EXPECT_LE(all.arc_begin(n), all.arc_end(n));
    for (uint32_t a = all.arc_begin(n); a < all.arc_end(n); ++a) {
      const fv::routing::RoadArc& arc = all.arc(a);
      EXPECT_LT(arc.target, all.node_count());
      EXPECT_LE(arc.geom_begin + arc.geom_count, all.geometry_count());
      EXPECT_LT(arc.name, 100000u);
      EXPECT_GT(arc.speed_kph, 0);
      EXPECT_TRUE(arc.forward() || arc.backward());
    }
  }
}

// Kiawah is a gated resort island: most of its streets are `access=private`.
// Until O5b that deleted them — 51 ways, 340 driveable arcs, i.e. the island's
// road network — and the diagnostic that mattered was that ZERO arcs carried
// kArcNoMotorVehicle afterwards: the roads were not marked unusable, they were
// absent, so the flags said nothing was wrong.
TEST(RoadGraphBuild, PrivateWaysStayInTheGraphCarryingTheirGate) {
  SKIP_WITHOUT_KIAWAH();
  fv::routing::RoadGraphBuildOptions strict;
  fv::routing::RoadGraphBuildStats strict_stats;
  RoadGraph strict_graph;
  ASSERT_EQ(
      fv::routing::BuildRoadGraph(KiawahInputs(), strict, &strict_graph, &strict_stats).code,
      fv::kOk);

  fv::routing::RoadGraphBuildOptions permissive;
  permissive.honor_access = false;
  fv::routing::RoadGraphBuildStats permissive_stats;
  RoadGraph permissive_graph;
  ASSERT_EQ(fv::routing::BuildRoadGraph(KiawahInputs(), permissive, &permissive_graph,
                                        &permissive_stats)
                .code,
            fv::kOk);

  // The private streets are all still here: the strict build differs from the
  // permissive one only by the handful of ways barred outright to everybody.
  EXPECT_EQ(strict_stats.ways_kept, permissive_stats.ways_kept - strict_stats.ways_dropped_access);
  EXPECT_LT(strict_stats.ways_dropped_access, 20);

  // And they are marked, per mode, rather than silently gone. Lower bounds
  // only: TestData grows (the whole-directory-total rule).
  EXPECT_GT(strict_stats.arcs_private_motor_vehicle, 200);  // measured 256
  EXPECT_EQ(permissive_stats.arcs_private_motor_vehicle, 0);

  // `bicycle=no` is real on this island and must keep biting — it is what
  // --ignore-access throws away along with the `private`, which is why the
  // two are not interchangeable.
  EXPECT_GT(strict_stats.arcs_no_bicycle, 0);
  EXPECT_EQ(permissive_stats.arcs_no_bicycle, 0);

  // The car network survives honouring access, which is the whole point.
  int drivable = 0;
  for (uint32_t i = 0; i < strict_graph.arc_count(); ++i) {
    const fv::routing::RoadArc& arc = strict_graph.arc(i);
    if (fv::routing::IsDriveable(arc.klass) && arc.motor_vehicle_allowed()) ++drivable;
  }
  EXPECT_GT(drivable, 1000);
}

// The private bits live in the byte the arc word had spare through O5, so
// they have to survive a save/load that never bumped its version number.
TEST(RoadGraphFormat, PrivateBitsSurviveTheRoundTrip) {
  SKIP_WITHOUT_KIAWAH();
  RoadGraph g;
  fv::routing::RoadGraphBuildOptions options;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph(KiawahInputs(), options, &g, &stats).code, fv::kOk);
  const fs::path path = ScratchDir() / "private-bits.fvroad";
  ASSERT_EQ(g.Save(path.string()).code, fv::kOk);

  RoadGraph back;
  ASSERT_EQ(RoadGraph::Load(path.string(), &back).code, fv::kOk);
  ASSERT_EQ(back.arc_count(), g.arc_count());
  int64_t priv = 0;
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    EXPECT_EQ(back.arc(i).flags, g.arc(i).flags) << "arc " << i;
    if (back.arc(i).motor_vehicle_private()) ++priv;
  }
  EXPECT_EQ(priv, stats.arcs_private_motor_vehicle);
  // The other fields still land where they always did — the extra bits went
  // into spare space, they did not move anything.
  EXPECT_EQ(back.arc(0).klass, g.arc(0).klass);
  EXPECT_EQ(back.arc(0).speed_kph, g.arc(0).speed_kph);
}

// `access=private` is a default, not the last word: a mode key overrides it.
// Kiawah's leisure-trail network is exactly that shape — private to drive,
// bicycle=yes — and reading `access` as final deleted every trail on the
// island from the bicycle graph.
TEST(RoadGraphBuild, ModeAccessTagsOverrideTheGenericAccessTag) {
  const char* kOsm = R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.7000000" lon="-80.0000000"/>
 <node id="2" lat="32.7000000" lon="-80.0100000"/>
 <node id="3" lat="32.7050000" lon="-80.0000000"/>
 <node id="4" lat="32.7050000" lon="-80.0100000"/>
 <node id="5" lat="32.7100000" lon="-80.0000000"/>
 <node id="6" lat="32.7100000" lon="-80.0100000"/>
 <node id="7" lat="32.7150000" lon="-80.0000000"/>
 <node id="8" lat="32.7150000" lon="-80.0100000"/>
 <way id="301">
  <nd ref="1"/><nd ref="2"/>
  <tag k="highway" v="cycleway"/><tag k="name" v="Trail"/>
  <tag k="access" v="private"/><tag k="bicycle" v="yes"/>
  <tag k="foot" v="yes"/><tag k="motor_vehicle" v="no"/>
 </way>
 <way id="302">
  <nd ref="3"/><nd ref="4"/>
  <tag k="highway" v="service"/><tag k="name" v="Gated"/>
  <tag k="access" v="private"/>
 </way>
 <way id="303">
  <nd ref="5"/><nd ref="6"/>
  <tag k="highway" v="tertiary"/><tag k="name" v="Parkway"/>
  <tag k="access" v="private"/><tag k="bicycle" v="no"/>
  <tag k="foot" v="no"/><tag k="motor_vehicle" v="yes"/>
 </way>
 <way id="304">
  <nd ref="7"/><nd ref="8"/>
  <tag k="highway" v="footway"/><tag k="name" v="Boardwalk"/>
  <tag k="vehicle" v="no"/>
 </way>
</osm>
)";
  const fs::path path = ScratchDir() / "access-modes.osm";
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << kOsm;
  }
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, {}, &g, nullptr).code, fv::kOk);

  std::map<std::string, const fv::routing::RoadArc*> by_name;
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    by_name[g.name(g.arc(i).name)] = &g.arc(i);
  }

  // "Gated" is `access=private` and nothing else. It is NOT barred — private
  // is permission the router lacks, not an absent road — so it stays, marked
  // private to all three modes. (Before O5b this way was deleted, which on a
  // gated community deleted the street network.)
  ASSERT_EQ(by_name.count("Gated"), 1u);
  EXPECT_TRUE(by_name["Gated"]->motor_vehicle_allowed());
  EXPECT_TRUE(by_name["Gated"]->bicycle_allowed());
  EXPECT_TRUE(by_name["Gated"]->foot_allowed());
  EXPECT_TRUE(by_name["Gated"]->motor_vehicle_private());
  EXPECT_TRUE(by_name["Gated"]->bicycle_private());
  EXPECT_TRUE(by_name["Gated"]->foot_private());

  ASSERT_EQ(by_name.count("Trail"), 1u);
  EXPECT_TRUE(by_name["Trail"]->bicycle_allowed());
  EXPECT_TRUE(by_name["Trail"]->foot_allowed());
  EXPECT_FALSE(by_name["Trail"]->motor_vehicle_allowed());
  // An explicit mode `yes` beats the generic `private` outright: a bike on
  // this trail is not a guest, it is the intended traffic.
  EXPECT_FALSE(by_name["Trail"]->bicycle_private());
  EXPECT_FALSE(by_name["Trail"]->foot_private());

  ASSERT_EQ(by_name.count("Parkway"), 1u);
  EXPECT_FALSE(by_name["Parkway"]->bicycle_allowed());
  EXPECT_FALSE(by_name["Parkway"]->foot_allowed());
  EXPECT_TRUE(by_name["Parkway"]->motor_vehicle_allowed());
  EXPECT_FALSE(by_name["Parkway"]->motor_vehicle_private());

  // `vehicle` is bicycle AND motor_vehicle, so it denies both — and says
  // nothing about walking, which is the whole point of a boardwalk.
  ASSERT_EQ(by_name.count("Boardwalk"), 1u);
  EXPECT_FALSE(by_name["Boardwalk"]->bicycle_allowed());
  EXPECT_FALSE(by_name["Boardwalk"]->motor_vehicle_allowed());
  EXPECT_TRUE(by_name["Boardwalk"]->foot_allowed());
}

// ---------------------------------------------------------------------------
// Turn restrictions (O5)
// ---------------------------------------------------------------------------

// A plain crossroads: C in the middle with arms S, N, W and E, plus a bypass
// from W round to N so there is always a legal way to get anywhere. Every arm
// is its own way, which is what a restriction relation names.
//
//        N(3)
//         |    \  w305 (bypass)
//   W(4)--C(1)--E(5)
//         |
//        S(2)
std::string CrossroadsOsm(const std::string& relations) {
  return R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.7000000" lon="-80.0000000"/>
 <node id="2" lat="32.6900000" lon="-80.0000000"/>
 <node id="3" lat="32.7100000" lon="-80.0000000"/>
 <node id="4" lat="32.7000000" lon="-80.0100000"/>
 <node id="5" lat="32.7000000" lon="-79.9900000"/>
 <way id="301"><nd ref="2"/><nd ref="1"/>
  <tag k="highway" v="residential"/><tag k="name" v="South Road"/></way>
 <way id="302"><nd ref="1"/><nd ref="3"/>
  <tag k="highway" v="residential"/><tag k="name" v="North Road"/></way>
 <way id="303"><nd ref="1"/><nd ref="4"/>
  <tag k="highway" v="residential"/><tag k="name" v="West Road"/></way>
 <way id="304"><nd ref="1"/><nd ref="5"/>
  <tag k="highway" v="residential"/><tag k="name" v="East Road"/></way>
 <way id="305"><nd ref="4"/><nd ref="3"/>
  <tag k="highway" v="residential"/><tag k="name" v="Bypass"/></way>
)" + relations + "</osm>\n";
}

// from way 301 (arriving from the south), via node 1, to `to_way`.
std::string RestrictionRelation(const char* value, int to_way, const char* except = nullptr) {
  std::string r = " <relation id=\"900\">\n";
  r += "  <member type=\"way\" ref=\"301\" role=\"from\"/>\n";
  r += "  <member type=\"node\" ref=\"1\" role=\"via\"/>\n";
  r += "  <member type=\"way\" ref=\"" + std::to_string(to_way) + "\" role=\"to\"/>\n";
  r += "  <tag k=\"type\" v=\"restriction\"/>\n";
  r += std::string("  <tag k=\"restriction\" v=\"") + value + "\"/>\n";
  if (except != nullptr) r += std::string("  <tag k=\"except\" v=\"") + except + "\"/>\n";
  r += " </relation>\n";
  return r;
}

std::string WriteCrossroads(const char* name, const std::string& relations) {
  const fs::path path = ScratchDir() / name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << CrossroadsOsm(relations);
  out.close();
  return path.string();
}

TEST(RoadGraphRestrictions, NoLeftTurnResolvesOntoTheViaNodesArcs) {
  const std::string osm =
      WriteCrossroads("cross-noleft.osm", RestrictionRelation("no_left_turn", 303));
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({osm}, {}, &g, &stats).code, fv::kOk);

  EXPECT_EQ(stats.restrictions_seen, 1);
  EXPECT_EQ(stats.restrictions_applied, 1);
  EXPECT_EQ(stats.restrictions_unresolved, 0);
  ASSERT_EQ(g.restriction_count(), 1u);

  const uint32_t c = NodeForOsmId(g, 1);
  const uint32_t s = NodeForOsmId(g, 2);
  const uint32_t w = NodeForOsmId(g, 4);
  const uint32_t n = NodeForOsmId(g, 3);

  const fv::routing::TurnRestriction& r = g.restriction(0);
  EXPECT_EQ(r.via_node, c);
  EXPECT_EQ(r.kind, fv::routing::TurnRestrictionKind::kNo);
  // `from` is the arc of the via node facing back down the way the driver
  // came in on — that is what "how did I arrive" resolves to at the junction.
  EXPECT_EQ(r.from_arc, g.ArcBetween(c, s));
  EXPECT_EQ(r.to_arc, g.ArcBetween(c, w));

  EXPECT_TRUE(g.node_restricted(c));
  EXPECT_FALSE(g.node_restricted(n));

  // The forbidden turn, and the three that are not.
  EXPECT_FALSE(g.TurnAllowed(c, g.ArcBetween(c, s), g.ArcBetween(c, w)));
  EXPECT_TRUE(g.TurnAllowed(c, g.ArcBetween(c, s), g.ArcBetween(c, n)));
  EXPECT_TRUE(g.TurnAllowed(c, g.ArcBetween(c, n), g.ArcBetween(c, w)));
  // Neither end of a route is a turn.
  EXPECT_TRUE(g.TurnAllowed(c, fv::routing::kNoArc, g.ArcBetween(c, w)));
}

TEST(RoadGraphRestrictions, OnlyStraightOnForbidsEveryOtherExit) {
  const std::string osm =
      WriteCrossroads("cross-only.osm", RestrictionRelation("only_straight_on", 302));
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({osm}, {}, &g, nullptr).code, fv::kOk);
  ASSERT_EQ(g.restriction_count(), 1u);
  EXPECT_EQ(g.restriction(0).kind, fv::routing::TurnRestrictionKind::kOnly);

  const uint32_t c = NodeForOsmId(g, 1);
  const uint32_t s = NodeForOsmId(g, 2);
  const uint32_t from = g.ArcBetween(c, s);
  EXPECT_TRUE(g.TurnAllowed(c, from, g.ArcBetween(c, NodeForOsmId(g, 3))));   // straight
  EXPECT_FALSE(g.TurnAllowed(c, from, g.ArcBetween(c, NodeForOsmId(g, 4))));  // left
  EXPECT_FALSE(g.TurnAllowed(c, from, g.ArcBetween(c, NodeForOsmId(g, 5))));  // right
  EXPECT_FALSE(g.TurnAllowed(c, from, from));                                 // U-turn
  // An only_* binds the approach it names and no other.
  const uint32_t other = g.ArcBetween(c, NodeForOsmId(g, 5));
  EXPECT_TRUE(g.TurnAllowed(c, other, g.ArcBetween(c, NodeForOsmId(g, 4))));
}

TEST(RoadGraphRestrictions, ExceptMotorcarAndBuildOptionBothSuppressIt) {
  const std::string with_except =
      WriteCrossroads("cross-except.osm",
                      RestrictionRelation("no_left_turn", 303, "bicycle;motorcar"));
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({with_except}, {}, &g, &stats).code, fv::kOk);
  EXPECT_EQ(stats.restrictions_seen, 1);
  EXPECT_EQ(stats.restrictions_excepted, 1);
  EXPECT_EQ(g.restriction_count(), 0u);

  // An except list that does not cover a car leaves the restriction standing.
  const std::string bicycle_only =
      WriteCrossroads("cross-except-bike.osm",
                      RestrictionRelation("no_left_turn", 303, "bicycle"));
  RoadGraph g2;
  ASSERT_EQ(fv::routing::BuildRoadGraph({bicycle_only}, {}, &g2, nullptr).code, fv::kOk);
  EXPECT_EQ(g2.restriction_count(), 1u);

  // And the build option turns the whole reading off.
  fv::routing::RoadGraphBuildOptions options;
  options.honor_turn_restrictions = false;
  RoadGraph g3;
  fv::routing::RoadGraphBuildStats stats3;
  ASSERT_EQ(fv::routing::BuildRoadGraph({bicycle_only}, options, &g3, &stats3).code, fv::kOk);
  EXPECT_EQ(g3.restriction_count(), 0u);
  EXPECT_EQ(stats3.restrictions_seen, 0);
  // Turning restrictions off must not change the graph in any other way.
  EXPECT_EQ(g3.node_count(), g2.node_count());
  EXPECT_EQ(g3.arc_count(), g2.arc_count());
}

TEST(RoadGraphRestrictions, ViaWayIsCountedAndNotApplied) {
  std::string relation =
      " <relation id=\"901\">\n"
      "  <member type=\"way\" ref=\"301\" role=\"from\"/>\n"
      "  <member type=\"way\" ref=\"302\" role=\"via\"/>\n"
      "  <member type=\"way\" ref=\"303\" role=\"to\"/>\n"
      "  <tag k=\"type\" v=\"restriction\"/>\n"
      "  <tag k=\"restriction\" v=\"no_u_turn\"/>\n"
      " </relation>\n";
  const std::string osm = WriteCrossroads("cross-viaway.osm", relation);
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({osm}, {}, &g, &stats).code, fv::kOk);
  EXPECT_EQ(stats.restrictions_seen, 1);
  EXPECT_EQ(stats.restrictions_via_way, 1);
  EXPECT_EQ(stats.restrictions_applied, 0);
  EXPECT_EQ(g.restriction_count(), 0u);
}

TEST(RoadGraphRestrictions, RelationNamingAWayThatIsNotInTheGraphIsUnresolved) {
  // Way 999 does not exist, so there is no arc at the via node to hang the
  // restriction on. That is data, not a build failure.
  const std::string osm =
      WriteCrossroads("cross-missing.osm", RestrictionRelation("no_right_turn", 999));
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({osm}, {}, &g, &stats).code, fv::kOk);
  EXPECT_EQ(stats.restrictions_seen, 1);
  EXPECT_EQ(stats.restrictions_unresolved, 1);
  EXPECT_EQ(g.restriction_count(), 0u);
}

TEST(RoadGraphRestrictions, TheKiawahExportsResolveEveryRestrictionTheyCarry) {
  SKIP_WITHOUT_KIAWAH();
  RoadGraph g;
  fv::routing::RoadGraphBuildOptions options;
  options.honor_access = false;  // the gated-resort caveat, as elsewhere
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph(KiawahInputs(), options, &g, &stats).code, fv::kOk);

  // map.osm carries five `type=restriction` relations (two no_left_turn,
  // three no_u_turn) and the other three exports carry none. Real data, so
  // this is a lower bound plus an exactness claim about what it resolves to,
  // not a total over a directory that may grow.
  EXPECT_GE(stats.restrictions_seen, 5);
  EXPECT_EQ(stats.restrictions_seen, stats.restrictions_applied +
                                        stats.restrictions_via_way +
                                        stats.restrictions_unresolved +
                                        stats.restrictions_excepted);
  EXPECT_EQ(g.restriction_count(), static_cast<uint32_t>(stats.restrictions_applied));

  // Every one names arcs of its own via node, in range, both ways round.
  for (uint32_t i = 0; i < g.restriction_count(); ++i) {
    const fv::routing::TurnRestriction& r = g.restriction(i);
    ASSERT_LT(r.via_node, g.node_count());
    EXPECT_GE(r.from_arc, g.arc_begin(r.via_node));
    EXPECT_LT(r.from_arc, g.arc_end(r.via_node));
    EXPECT_GE(r.to_arc, g.arc_begin(r.via_node));
    EXPECT_LT(r.to_arc, g.arc_end(r.via_node));
    EXPECT_TRUE(g.node_restricted(r.via_node));
    EXPECT_FALSE(g.TurnAllowed(r.via_node, r.from_arc, r.to_arc));
  }
}

TEST(RoadGraphFormat, RestrictionsSurviveTheRoundTripAndVersionOneStillLoads) {
  const std::string osm =
      WriteCrossroads("cross-format.osm", RestrictionRelation("no_left_turn", 303));
  RoadGraph built;
  ASSERT_EQ(fv::routing::BuildRoadGraph({osm}, {}, &built, nullptr).code, fv::kOk);
  ASSERT_EQ(built.restriction_count(), 1u);

  const fs::path out = ScratchDir() / "cross.fvroad";
  ASSERT_EQ(built.Save(out.string()).code, fv::kOk);
  RoadGraph loaded;
  ASSERT_EQ(RoadGraph::Load(out.string(), &loaded).code, fv::kOk);
  ASSERT_EQ(loaded.restriction_count(), 1u);
  EXPECT_EQ(loaded.restriction(0).via_node, built.restriction(0).via_node);
  EXPECT_EQ(loaded.restriction(0).from_arc, built.restriction(0).from_arc);
  EXPECT_EQ(loaded.restriction(0).to_arc, built.restriction(0).to_arc);
  EXPECT_EQ(loaded.restriction(0).kind, built.restriction(0).kind);
  EXPECT_EQ(loaded.state_count(), built.state_count());
  // The via node is split into one state per arc plus one for "arrived along
  // nothing"; every other node is still exactly itself.
  const uint32_t degree =
      built.arc_end(built.restriction(0).via_node) - built.arc_begin(built.restriction(0).via_node);
  EXPECT_EQ(built.state_count(), built.node_count() + degree + 1);

  // A version-1 file has no restriction table and no count field at all. Make
  // one out of the version-2 bytes: version is the word after the 8-byte
  // magic, and the count is the last word of the header.
  std::string bytes = DowngradeToV2(ReadBytes(out));
  ASSERT_GT(bytes.size(), 36u);
  bytes[8] = 1;
  bytes.erase(32, 4);  // the restriction count
  bytes.resize(bytes.size() - 16);  // and the one restriction record
  const fs::path v1 = ScratchDir() / "cross-v1.fvroad";
  {
    std::ofstream o(v1, std::ios::binary | std::ios::trunc);
    o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }
  RoadGraph old;
  ASSERT_EQ(RoadGraph::Load(v1.string(), &old).code, fv::kOk);
  EXPECT_EQ(old.restriction_count(), 0u);
  EXPECT_EQ(old.node_count(), built.node_count());
  EXPECT_EQ(old.arc_count(), built.arc_count());
  EXPECT_EQ(old.state_count(), old.node_count());
}

// ---------------------------------------------------------------------------
// Ferries and tolls (O5e)
// ---------------------------------------------------------------------------

// A bay with three ways across it, chosen so the three are separable by time
// alone and in a known order: a short tolled bridge (fastest), a ferry calling
// at a mid-bay island, and a long free road round the head of the bay
// (slowest). All three share the two shore nodes, so the graph stays connected
// whichever of them a query refuses.
//
//              I(32.75,-79.95) -- slipway -- S
//       ferry /  duration 00:45  \ ferry
//   A(32.70,-80.00) ==== toll bridge ==== B(32.70,-79.90)
//       \                                /
//            L(32.40,-79.95), secondary
//
// The island's slipway is what makes I a junction, so the ferry way is cut
// into TWO edges — which is the case that shows one duration becoming one
// speed for the whole crossing rather than per edge.
const char* BayOsm() {
  return R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.7000000" lon="-80.0000000"/>
 <node id="2" lat="32.7000000" lon="-79.9000000"/>
 <node id="3" lat="32.7500000" lon="-79.9500000"/>
 <node id="4" lat="32.4000000" lon="-79.9500000"/>
 <node id="5" lat="32.7510000" lon="-79.9500000"/>
 <way id="201">
  <nd ref="1"/><nd ref="2"/>
  <tag k="highway" v="primary"/><tag k="name" v="Toll Bridge"/>
  <tag k="maxspeed" v="80"/><tag k="toll" v="yes"/>
 </way>
 <way id="202">
  <nd ref="1"/><nd ref="3"/><nd ref="2"/>
  <tag k="route" v="ferry"/><tag k="name" v="Bay Ferry"/>
  <tag k="duration" v="00:45"/>
 </way>
 <way id="203">
  <nd ref="1"/><nd ref="4"/><nd ref="2"/>
  <tag k="highway" v="secondary"/><tag k="name" v="Long Way Round"/>
 </way>
 <way id="204">
  <nd ref="3"/><nd ref="5"/>
  <tag k="highway" v="service"/><tag k="name" v="Island Landing"/>
 </way>
</osm>
)";
}

std::string WriteBayOsm() {
  const fs::path path = ScratchDir() / "bay.osm";
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << BayOsm();
  out.close();
  return path.string();
}

// All three crossings run between the same two shore nodes — the mid-bay
// points are used once each and so stay shape points, exactly as they should.
// That makes them PARALLEL edges, which ArcBetween cannot tell apart, so the
// bay's tests find an arc by the name of the way it came from.
const fv::routing::RoadArc* ArcNamed(const RoadGraph& g, const std::string& name) {
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    if (g.name(g.arc(i).name) == name) return &g.arc(i);
  }
  return nullptr;
}

int CountNamed(const RoadGraph& g, const std::string& name) {
  int n = 0;
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    if (g.name(g.arc(i).name) == name) ++n;
  }
  return n;
}

TEST(RoadGraphFerry, RouteFerryWaysBecomeArcsOfTheirOwnClass) {
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({WriteBayOsm()}, {}, &g, &stats).code, fv::kOk);

  // The ferry has no `highway` tag at all, so before O5e it was not in the
  // graph and "avoid the ferry" had nothing to avoid.
  EXPECT_EQ(stats.ways_ferry, 1);
  EXPECT_EQ(stats.ferries_timed, 1);
  EXPECT_EQ(stats.arcs_ferry, 4);  // two legs either side of the island, both ways
  EXPECT_EQ(stats.arcs_toll, 2);   // one bridge edge, both directions

  const fv::routing::RoadArc* leg = ArcNamed(g, "Bay Ferry");
  ASSERT_NE(leg, nullptr);
  EXPECT_EQ(leg->klass, RoadClass::kFerry);
  EXPECT_TRUE(leg->is_ferry());
  EXPECT_FALSE(leg->tolled());
  EXPECT_EQ(g.name(leg->name), "Bay Ferry");
  // A boat goes both ways and carries a car unless told otherwise.
  EXPECT_TRUE(leg->forward());
  EXPECT_TRUE(leg->backward());
  EXPECT_TRUE(leg->motor_vehicle_allowed());
  EXPECT_TRUE(fv::routing::IsDriveable(RoadClass::kFerry));

  // `highway=ferry` is not a tag OSM uses, and must not become this class by
  // the back door — only `route=ferry` does.
  EXPECT_EQ(fv::routing::RoadClassFromHighwayTag("ferry"), RoadClass::kNone);
  EXPECT_EQ(fv::routing::RoadClassFromName("ferry"), RoadClass::kFerry);
  EXPECT_STREQ(fv::routing::RoadClassName(RoadClass::kFerry), "ferry");
}

TEST(RoadGraphFerry, TollIsABitOnAnOrdinaryRoadNotAClass) {
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({WriteBayOsm()}, {}, &g, nullptr).code, fv::kOk);
  const fv::routing::RoadArc* bridge = ArcNamed(g, "Toll Bridge");
  ASSERT_NE(bridge, nullptr);
  // A tolled motorway is still a motorway: the class, the speed and the name
  // are untouched, and only the bit is added.
  EXPECT_TRUE(bridge->tolled());
  EXPECT_FALSE(bridge->is_ferry());
  EXPECT_EQ(bridge->klass, RoadClass::kPrimary);
  EXPECT_EQ(bridge->speed_kph, 80);
}

// The speed of a crossing is its own duration over its own length, and the
// whole way gets that one speed however many edges it is cut into.
TEST(RoadGraphFerry, DurationSetsTheSpeedOverTheWaysWholeLength) {
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({WriteBayOsm()}, {}, &g, nullptr).code, fv::kOk);
  const uint32_t a = NodeForOsmId(g, 1), b = NodeForOsmId(g, 2), f = NodeForOsmId(g, 3);
  const fv::routing::RoadArc* west = ArcBetween(g, a, f);
  const fv::routing::RoadArc* east = ArcBetween(g, f, b);
  ASSERT_NE(west, nullptr);
  ASSERT_NE(east, nullptr);
  EXPECT_EQ(west->speed_kph, east->speed_kph) << "one boat, one speed";

  const double total_km = (west->length_m + east->length_m) / 1000.0;
  const double implied = total_km / (2700.0 / 3600.0);  // 00:45
  EXPECT_NEAR(west->speed_kph, implied, 1.0);           // measured 19 km/h
  EXPECT_NE(west->speed_kph, fv::routing::DefaultSpeedKph(RoadClass::kFerry))
      << "the class default should have been displaced by the duration";

  // And the two legs together take the duration the tag stated.
  EXPECT_NEAR(west->travel_seconds() + east->travel_seconds(), 2700.0, 90.0);
}

TEST(RoadGraphFerry, DurationShorthandsAllMeanTheSameThing) {
  // OSM writes `duration` as hh:mm:ss and shortens it — and the trap is that
  // the shortest form is MINUTES, so "45" and "00:45" are the same crossing.
  const char* kForms[] = {"00:45", "45", "0:45:00", "00:45:00"};
  uint8_t speeds[4] = {0, 0, 0, 0};
  for (int i = 0; i < 4; ++i) {
    std::string osm = BayOsm();
    const std::string from = "<tag k=\"duration\" v=\"00:45\"/>";
    const std::string to = std::string("<tag k=\"duration\" v=\"") + kForms[i] + "\"/>";
    osm.replace(osm.find(from), from.size(), to);
    const fs::path path = ScratchDir() / "bay-duration.osm";
    {
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      out << osm;
    }
    RoadGraph g;
    ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, {}, &g, nullptr).code, fv::kOk)
        << kForms[i];
    const fv::routing::RoadArc* leg = ArcNamed(g, "Bay Ferry");
    ASSERT_NE(leg, nullptr) << kForms[i];
    speeds[i] = leg->speed_kph;
  }
  EXPECT_EQ(speeds[0], speeds[1]) << "a bare number is minutes, not seconds";
  EXPECT_EQ(speeds[0], speeds[2]);
  EXPECT_EQ(speeds[0], speeds[3]);
}

TEST(RoadGraphFerry, AnUnparsableOrAbsentDurationFallsBackToTheClassDefault) {
  const char* kBad[] = {"", "about an hour", "::", "-5"};
  for (const char* form : kBad) {
    std::string osm = BayOsm();
    const std::string from = "<tag k=\"duration\" v=\"00:45\"/>";
    const std::string to = std::string("<tag k=\"duration\" v=\"") + form + "\"/>";
    osm.replace(osm.find(from), from.size(), to);
    const fs::path path = ScratchDir() / "bay-bad-duration.osm";
    {
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      out << osm;
    }
    RoadGraph g;
    fv::routing::RoadGraphBuildStats stats;
    ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, {}, &g, &stats).code, fv::kOk)
        << form;
    // Still a ferry, still in the graph — just at the class's assumed speed.
    EXPECT_EQ(stats.ways_ferry, 1) << form;
    EXPECT_EQ(stats.ferries_timed, 0) << form;
    const fv::routing::RoadArc* leg = ArcNamed(g, "Bay Ferry");
    ASSERT_NE(leg, nullptr) << form;
    EXPECT_EQ(leg->speed_kph, fv::routing::DefaultSpeedKph(RoadClass::kFerry)) << form;
  }
}

TEST(RoadGraphFerry, IncludeFerriesOffReproducesThePreO5eGraph) {
  fv::routing::RoadGraphBuildOptions no_ferries;
  no_ferries.include_ferries = false;
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({WriteBayOsm()}, no_ferries, &g, &stats).code, fv::kOk);
  EXPECT_EQ(stats.ways_ferry, 0);
  EXPECT_EQ(stats.arcs_ferry, 0);
  // The way carried no `highway` tag, so it is simply not there.
  EXPECT_EQ(CountNamed(g, "Bay Ferry"), 0);
  for (uint32_t i = 0; i < g.arc_count(); ++i) EXPECT_FALSE(g.arc(i).is_ferry());
  // The island keeps its slipway and is now an island in the graph too — a
  // component of its own, which is the honest picture of a bay with no boat.
  EXPECT_EQ(CountNamed(g, "Island Landing"), 2);
  // The toll bit is not a ferry thing and is unaffected.
  EXPECT_EQ(stats.arcs_toll, 2);
}

TEST(RoadGraphFormat, FerryClassAndTollBitSurviveTheRoundTrip) {
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({WriteBayOsm()}, {}, &g, &stats).code, fv::kOk);
  const fs::path path = ScratchDir() / "ferry-toll.fvroad";
  ASSERT_EQ(g.Save(path.string()).code, fv::kOk);

  RoadGraph back;
  ASSERT_EQ(RoadGraph::Load(path.string(), &back).code, fv::kOk);
  ASSERT_EQ(back.arc_count(), g.arc_count());
  int64_t ferries = 0, tolled = 0;
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    EXPECT_EQ(back.arc(i).flags, g.arc(i).flags) << "arc " << i;
    EXPECT_EQ(back.arc(i).klass, g.arc(i).klass) << "arc " << i;
    EXPECT_EQ(back.arc(i).speed_kph, g.arc(i).speed_kph) << "arc " << i;
    if (back.arc(i).is_ferry()) ++ferries;
    if (back.arc(i).tolled()) ++tolled;
  }
  // The toll bit went into bit 9, above the O5b access bits and still inside
  // the arc word's spare byte, so no field moved to make room for it.
  EXPECT_EQ(ferries, stats.arcs_ferry);
  EXPECT_EQ(tolled, stats.arcs_toll);
}

// ---------------------------------------------------------------------------
// Beaches
// ---------------------------------------------------------------------------

/// A beach polygon whose seaward edge is the coastline's nodes 91-93, a path
/// ending 11 m inside it, and a path ending 33 m outside it inside a golf
/// bunker. Coastline node 90 lies 94 m west of the beach.
///
///   201                203
///    |                  |
///    |          (bunker around 204)
///   95 ---202---------- 96          beach polygon 95-96-93-92-91
///    |                   |
///   90 -- 91 ---- 92 ---- 93 -- 94  coastline
std::string BeachOsm(const std::string& path_a_tags = "") {
  return R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="90" lat="32.6000000" lon="-80.0000000"/>
 <node id="91" lat="32.6000000" lon="-79.9990000"/>
 <node id="92" lat="32.6000000" lon="-79.9980000"/>
 <node id="93" lat="32.6000000" lon="-79.9970000"/>
 <node id="94" lat="32.6000000" lon="-79.9960000"/>
 <node id="95" lat="32.6010000" lon="-79.9990000"/>
 <node id="96" lat="32.6010000" lon="-79.9970000"/>
 <node id="201" lat="32.6030000" lon="-79.9982000"/>
 <node id="202" lat="32.6009000" lon="-79.9982000"/>
 <node id="203" lat="32.6040000" lon="-79.9975000"/>
 <node id="204" lat="32.6013000" lon="-79.9975000"/>
 <node id="401" lat="32.6012000" lon="-79.9977000"/>
 <node id="402" lat="32.6012000" lon="-79.9973000"/>
 <node id="403" lat="32.6015000" lon="-79.9973000"/>
 <node id="404" lat="32.6015000" lon="-79.9977000"/>
 <way id="900">
  <nd ref="90"/><nd ref="91"/><nd ref="92"/><nd ref="93"/><nd ref="94"/>
  <tag k="natural" v="coastline"/>
 </way>
 <way id="901">
  <nd ref="91"/><nd ref="95"/><nd ref="96"/><nd ref="93"/><nd ref="92"/><nd ref="91"/>
  <tag k="natural" v="beach"/>
 </way>
 <way id="400">
  <nd ref="401"/><nd ref="402"/><nd ref="403"/><nd ref="404"/><nd ref="401"/>
  <tag k="natural" v="sand"/><tag k="golf" v="bunker"/>
 </way>
 <way id="301">
  <nd ref="201"/><nd ref="202"/>
  <tag k="highway" v="path"/><tag k="name" v="Boardwalk A"/>)" +
         path_a_tags + R"(
 </way>
 <way id="302">
  <nd ref="203"/><nd ref="204"/>
  <tag k="highway" v="path"/><tag k="name" v="Boardwalk B"/>
 </way>
</osm>
)";
}

std::string WriteBeachOsm(const std::string& path_a_tags = "") {
  const fs::path path = ScratchDir() / "beach.osm";
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << BeachOsm(path_a_tags);
  out.close();
  return path.string();
}

fv::routing::RoadGraphBuildOptions BeachOptions() {
  fv::routing::RoadGraphBuildOptions options;
  options.beaches = true;
  return options;
}

int CountClass(const RoadGraph& g, RoadClass klass) {
  int n = 0;
  for (uint32_t i = 0; i < g.arc_count(); ++i) n += g.arc(i).klass == klass ? 1 : 0;
  return n;
}

TEST(RoadGraphBeach, OneRunAlongTheCoastlineAndOneAccessArc) {
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({WriteBeachOsm()}, BeachOptions(), &g, &stats).code,
            fv::kOk);

  EXPECT_EQ(stats.beach_polygons, 1);  // the bunker is not a beach
  EXPECT_EQ(stats.coastline_ways, 1);
  EXPECT_EQ(stats.beach_runs, 1);
  EXPECT_EQ(stats.beach_access_arcs, 1);  // Boardwalk B ends 33 m out
  EXPECT_EQ(stats.beach_access_unreached, 0);
  // 91 -> 93 only: 90 and 94 are 94 m from the polygon.
  EXPECT_NEAR(stats.beach_run_m, 187.5, 1.0);

  // The access split cuts the run in two: 91 -> split and split -> 93.
  EXPECT_EQ(CountClass(g, RoadClass::kBeach), 4);
  EXPECT_EQ(CountClass(g, RoadClass::kBeachAccess), 2);

  const uint32_t n202 = NodeForOsmId(g, 202);
  const fv::routing::RoadArc* access = nullptr;
  for (uint32_t a = g.arc_begin(n202); a < g.arc_end(n202); ++a) {
    if (g.arc(a).klass == RoadClass::kBeachAccess) access = &g.arc(a);
  }
  ASSERT_NE(access, nullptr);
  EXPECT_NEAR(access->length_m, 100.1, 0.5);
  EXPECT_TRUE(access->forward());
  EXPECT_TRUE(access->backward());
  EXPECT_EQ(access->name, 0u);

  // The split point is a new node on the water's edge, with a negative id.
  const RoadNode& split = g.node(access->target);
  EXPECT_LT(split.osm_id, 0);
  EXPECT_NEAR(split.lat_e7 * 1e-7, 32.6000, 1e-7);
  EXPECT_NEAR(split.lon_e7 * 1e-7, -79.9982, 1e-7);

  const fv::routing::RoadArc* run = nullptr;
  for (uint32_t a = g.arc_begin(access->target); a < g.arc_end(access->target); ++a) {
    if (g.arc(a).klass == RoadClass::kBeach) run = &g.arc(a);
  }
  ASSERT_NE(run, nullptr);
  EXPECT_EQ(g.name(run->name), "Beach");
  EXPECT_EQ(run->speed_kph, fv::routing::DefaultSpeedKph(RoadClass::kBeach));

  EXPECT_TRUE(fv::routing::IsCycleable(RoadClass::kBeach));
  EXPECT_TRUE(fv::routing::IsCycleable(RoadClass::kBeachAccess));
  EXPECT_FALSE(fv::routing::IsDriveable(RoadClass::kBeach));
  EXPECT_FALSE(fv::routing::IsDriveable(RoadClass::kBeachAccess));
  EXPECT_EQ(fv::routing::RoadClassFromName("beach"), RoadClass::kBeach);
  EXPECT_EQ(fv::routing::RoadClassFromName("beach_access"), RoadClass::kBeachAccess);
  EXPECT_EQ(fv::routing::RoadClassFromHighwayTag("beach"), RoadClass::kNone);
  EXPECT_STREQ(fv::routing::RoadClassName(RoadClass::kBeachAccess), "beach_access");
}

TEST(RoadGraphBeach, OffByDefault) {
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({WriteBeachOsm()}, {}, &g, &stats).code, fv::kOk);
  EXPECT_EQ(stats.beach_polygons, 0);
  EXPECT_EQ(CountClass(g, RoadClass::kBeach), 0);
  EXPECT_EQ(CountClass(g, RoadClass::kBeachAccess), 0);
  EXPECT_EQ(g.node_count(), 4u);  // the two paths' ends
}

TEST(RoadGraphBeach, AccessArcCarriesTheWaysAccessBits) {
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({WriteBeachOsm(R"(<tag k="access" v="private"/>)")},
                                        BeachOptions(), &g, nullptr)
                .code,
            fv::kOk);
  int access_arcs = 0;
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    const fv::routing::RoadArc& a = g.arc(i);
    if (a.klass == RoadClass::kBeachAccess) {
      ++access_arcs;
      EXPECT_TRUE(a.foot_private());
      EXPECT_TRUE(a.bicycle_private());
    }
    if (a.klass == RoadClass::kBeach) EXPECT_FALSE(a.foot_private());
  }
  EXPECT_EQ(access_arcs, 2);
}

TEST(RoadGraphBeach, AShortBreakIsBridgedAndAnInletIsNot) {
  // Two beaches on one coastline, 56 m apart along it.
  const fs::path path = ScratchDir() / "inlet.osm";
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.6000000" lon="-80.0000000"/>
 <node id="2" lat="32.6000000" lon="-79.9997000"/>
 <node id="3" lat="32.6000000" lon="-79.9994000"/>
 <node id="4" lat="32.6000000" lon="-79.9991000"/>
 <node id="5" lat="32.6000000" lon="-79.9988000"/>
 <node id="6" lat="32.6000000" lon="-79.9985000"/>
 <node id="7" lat="32.6000000" lon="-79.9982000"/>
 <node id="11" lat="32.6005000" lon="-80.0000000"/>
 <node id="13" lat="32.6005000" lon="-79.9994000"/>
 <node id="15" lat="32.6005000" lon="-79.9988000"/>
 <node id="17" lat="32.6005000" lon="-79.9982000"/>
 <node id="21" lat="32.6020000" lon="-79.9997000"/>
 <node id="22" lat="32.6020000" lon="-79.9985000"/>
 <way id="50">
  <nd ref="1"/><nd ref="2"/><nd ref="3"/><nd ref="4"/><nd ref="5"/><nd ref="6"/><nd ref="7"/>
  <tag k="natural" v="coastline"/>
 </way>
 <way id="51">
  <nd ref="1"/><nd ref="11"/><nd ref="13"/><nd ref="3"/><nd ref="2"/><nd ref="1"/>
  <tag k="natural" v="beach"/>
 </way>
 <way id="52">
  <nd ref="5"/><nd ref="15"/><nd ref="17"/><nd ref="7"/><nd ref="6"/><nd ref="5"/>
  <tag k="natural" v="beach"/>
 </way>
 <way id="60">
  <nd ref="21"/><nd ref="22"/>
  <tag k="highway" v="path"/>
 </way>
</osm>
)";
  }
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  fv::routing::RoadGraphBuildOptions options = BeachOptions();
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, options, &g, &stats).code, fv::kOk);
  EXPECT_EQ(stats.beach_runs, 1);
  EXPECT_NEAR(stats.beach_run_m, 168.8, 1.0);

  options.beach_gap_m = 40.0;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, options, &g, &stats).code, fv::kOk);
  EXPECT_EQ(stats.beach_runs, 2);
  EXPECT_NEAR(stats.beach_run_m, 112.5, 1.0);
}

TEST(RoadGraphFormat, BeachClassesAndSyntheticNodesSurviveTheRoundTrip) {
  RoadGraph g;
  ASSERT_EQ(fv::routing::BuildRoadGraph({WriteBeachOsm()}, BeachOptions(), &g, nullptr).code,
            fv::kOk);
  const fs::path path = ScratchDir() / "beach.fvroad";
  ASSERT_EQ(g.Save(path.string()).code, fv::kOk);
  RoadGraph back;
  ASSERT_EQ(RoadGraph::Load(path.string(), &back).code, fv::kOk);
  ASSERT_EQ(back.node_count(), g.node_count());
  ASSERT_EQ(back.arc_count(), g.arc_count());
  for (uint32_t i = 0; i < g.node_count(); ++i) EXPECT_EQ(back.node(i).osm_id, g.node(i).osm_id);
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    EXPECT_EQ(back.arc(i).klass, g.arc(i).klass) << "arc " << i;
    EXPECT_EQ(back.arc(i).flags, g.arc(i).flags) << "arc " << i;
  }
}

TEST(RoadGraphBeach, KiawahGetsARunAlongTheSurfAndLeavesTheRoadsAlone) {
  SKIP_WITHOUT_KIAWAH();
  RoadGraph plain, beach;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph(kiawah_inputs, {}, &plain, nullptr).code, fv::kOk);
  ASSERT_EQ(fv::routing::BuildRoadGraph(kiawah_inputs, BeachOptions(), &beach, &stats).code,
            fv::kOk);

  EXPECT_GE(stats.beach_runs, 1);
  EXPECT_GT(stats.beach_run_m, 10000.0);
  EXPECT_GT(stats.beach_access_arcs, 20);
  EXPECT_EQ(stats.beach_relations_skipped, 0);

  // Access arcs split road ways at new vertices; the road centreline itself
  // does not change.
  auto road_km = [](const RoadGraph& g) {
    double m = 0.0;
    for (uint32_t i = 0; i < g.arc_count(); ++i) {
      const RoadClass k = g.arc(i).klass;
      if (k != RoadClass::kBeach && k != RoadClass::kBeachAccess) m += g.arc(i).length_m;
    }
    return m / 1000.0;
  };
  EXPECT_NEAR(road_km(beach), road_km(plain), 0.01);

  for (uint32_t i = 0; i < beach.arc_count(); ++i) {
    if (beach.arc(i).klass == RoadClass::kBeachAccess) {
      EXPECT_LE(beach.arc(i).length_m, 200.5f);
    }
  }
}

TEST(RoadGraphBuild, EmptyAndMissingInputsAreErrors) {
  RoadGraph g;
  EXPECT_EQ(fv::routing::BuildRoadGraph({}, {}, &g, nullptr).code, fv::kInvalidArg);
  EXPECT_EQ(fv::routing::BuildRoadGraph({KiawahPath("nope.osm")}, {}, &g, nullptr).code,
            fv::kIoError);
  EXPECT_EQ(fv::routing::BuildRoadGraph({KiawahPath("map.osm")}, {}, nullptr, nullptr).code,
            fv::kInvalidArg);
}

// ---------------------------------------------------------------------------
// Bike provision, posted speed and lanes
// ---------------------------------------------------------------------------

/// Eight separate two-node ways, one per tagging case, each named for it.
std::string BikeTagsOsm() {
  struct Case { const char* name; const char* tags; };
  const Case cases[] = {
      {"Right Lane Left Sharrow",
       R"(<tag k="cycleway:right" v="lane"/><tag k="cycleway:left" v="shared_lane"/>)"},
      {"Both Track", R"(<tag k="cycleway:both" v="track"/>)"},
      {"Plain Lane Left No",
       R"(<tag k="cycleway" v="lane"/><tag k="cycleway:left" v="no"/>)"},
      {"Oneway Left Lane", R"(<tag k="oneway" v="yes"/><tag k="cycleway:left" v="lane"/>)"},
      {"Oneway Contraflow Left",
       R"(<tag k="oneway" v="yes"/><tag k="cycleway:left" v="lane"/>)"
       R"(<tag k="cycleway:left:oneway" v="-1"/>)"},
      {"Separate", R"(<tag k="cycleway:right" v="separate"/>)"},
      {"Posted Four Lane", R"(<tag k="maxspeed" v="35 mph"/><tag k="lanes" v="4"/>)"},
      {"Unposted", ""},
  };
  std::string osm = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<osm version=\"0.6\">\n";
  int id = 1;
  for (const Case& c : cases) {
    const double lat = 33.80 + 0.01 * id;
    osm += " <node id=\"" + std::to_string(2 * id) + "\" lat=\"" + std::to_string(lat) +
           "\" lon=\"-84.40\"/>\n";
    osm += " <node id=\"" + std::to_string(2 * id + 1) + "\" lat=\"" + std::to_string(lat) +
           "\" lon=\"-84.39\"/>\n";
    osm += " <way id=\"" + std::to_string(100 + id) + "\"><nd ref=\"" + std::to_string(2 * id) +
           "\"/><nd ref=\"" + std::to_string(2 * id + 1) +
           "\"/><tag k=\"highway\" v=\"secondary\"/><tag k=\"name\" v=\"" + c.name + "\"/>" +
           c.tags + "</way>\n";
    ++id;
  }
  return osm + "</osm>\n";
}

/// The arc of `name` ridden with the way (`with_way`) or against it.
const fv::routing::RoadArc* NamedArc(const RoadGraph& g, const std::string& name, bool with_way) {
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    const bool reversed = (g.arc(i).flags & fv::routing::kArcGeomReversed) != 0;
    if (g.name(g.arc(i).name) == name && reversed != with_way) return &g.arc(i);
  }
  return nullptr;
}

RoadGraph BuildBikeTags(fv::routing::RoadGraphBuildStats* stats = nullptr) {
  const fs::path path = ScratchDir() / "bike-tags.osm";
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << BikeTagsOsm();
  }
  RoadGraph g;
  EXPECT_EQ(fv::routing::BuildRoadGraph({path.string()}, {}, &g, stats).code, fv::kOk);
  return g;
}

TEST(RoadGraphBike, ProvisionIsReadPerDirectionOfTravel) {
  using fv::routing::BikeProvision;
  const RoadGraph g = BuildBikeTags();
  auto bike = [&](const char* name, bool with_way) {
    const fv::routing::RoadArc* a = NamedArc(g, name, with_way);
    EXPECT_NE(a, nullptr) << name;
    return a != nullptr ? a->bike : BikeProvision::kNone;
  };
  // Right side with the way, left side against it.
  EXPECT_EQ(bike("Right Lane Left Sharrow", true), BikeProvision::kLane);
  EXPECT_EQ(bike("Right Lane Left Sharrow", false), BikeProvision::kSharedLane);
  EXPECT_EQ(bike("Both Track", true), BikeProvision::kTrack);
  EXPECT_EQ(bike("Both Track", false), BikeProvision::kTrack);
  // A side key beats the plain one.
  EXPECT_EQ(bike("Plain Lane Left No", true), BikeProvision::kLane);
  EXPECT_EQ(bike("Plain Lane Left No", false), BikeProvision::kNone);
  // On a one-way street a left-side lane is ridden with the traffic, unless it
  // is tagged as contraflow.
  EXPECT_EQ(bike("Oneway Left Lane", true), BikeProvision::kLane);
  EXPECT_EQ(bike("Oneway Contraflow Left", true), BikeProvision::kNone);
  // A side mapped as its own way is not provision on this one.
  EXPECT_EQ(bike("Separate", true), BikeProvision::kNone);
}

TEST(RoadGraphBike, PostedSpeedAndLanesAreRecorded) {
  fv::routing::RoadGraphBuildStats stats;
  const RoadGraph g = BuildBikeTags(&stats);
  const fv::routing::RoadArc* posted = NamedArc(g, "Posted Four Lane", true);
  const fv::routing::RoadArc* unposted = NamedArc(g, "Unposted", true);
  ASSERT_NE(posted, nullptr);
  ASSERT_NE(unposted, nullptr);
  EXPECT_TRUE(posted->speed_posted());
  EXPECT_EQ(posted->speed_kph, 56);
  EXPECT_EQ(posted->lanes, 4);
  EXPECT_FALSE(unposted->speed_posted());
  EXPECT_EQ(unposted->speed_kph, fv::routing::DefaultSpeedKph(RoadClass::kSecondary));
  EXPECT_EQ(unposted->lanes, 0);
  EXPECT_EQ(stats.arcs_speed_posted, 2);  // both arcs of the one posted way
  EXPECT_EQ(stats.arcs_bike_track, 2);
  EXPECT_EQ(stats.arcs_bike_lane, 3);
  EXPECT_EQ(stats.arcs_bike_shared_lane, 1);
}

/// `v3` with each arc's attribute word removed and the version set to 2.
/// Header: 8-byte magic, version, flags, then node, arc, geometry, name and
/// restriction counts; then nodes (16 bytes), the arc index, and the arcs.
std::string DowngradeToV2(const std::string& v3) {
  auto u32 = [&](size_t at) {
    uint32_t v = 0;
    for (int i = 3; i >= 0; --i) v = (v << 8) | static_cast<uint8_t>(v3[at + i]);
    return v;
  };
  const uint32_t nodes = u32(16), arcs = u32(20);
  const size_t arcs_at = 36 + static_cast<size_t>(nodes) * 16 + (static_cast<size_t>(nodes) + 1) * 4;
  std::string out = v3.substr(0, arcs_at);
  for (uint32_t i = 0; i < arcs; ++i) out.append(v3, arcs_at + static_cast<size_t>(i) * 28, 24);
  out.append(v3, arcs_at + static_cast<size_t>(arcs) * 28, std::string::npos);
  out[8] = 2;
  return out;
}

std::string ReadBytes(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

TEST(RoadGraphFormat, BikeAttributesSurviveTheRoundTripAndVersionTwoReadsThemClear) {
  const RoadGraph g = BuildBikeTags();
  const fs::path path = ScratchDir() / "bike.fvroad";
  ASSERT_EQ(g.Save(path.string()).code, fv::kOk);
  RoadGraph back;
  ASSERT_EQ(RoadGraph::Load(path.string(), &back).code, fv::kOk);
  ASSERT_EQ(back.arc_count(), g.arc_count());
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    EXPECT_EQ(back.arc(i).bike, g.arc(i).bike) << "arc " << i;
    EXPECT_EQ(back.arc(i).lanes, g.arc(i).lanes) << "arc " << i;
    EXPECT_EQ(back.arc(i).flags, g.arc(i).flags) << "arc " << i;
  }

  const fs::path v2 = ScratchDir() / "bike-v2.fvroad";
  {
    const std::string bytes = DowngradeToV2(ReadBytes(path));
    std::ofstream o(v2, std::ios::binary | std::ios::trunc);
    o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }
  RoadGraph old;
  ASSERT_EQ(RoadGraph::Load(v2.string(), &old).code, fv::kOk);
  ASSERT_EQ(old.arc_count(), g.arc_count());
  for (uint32_t i = 0; i < old.arc_count(); ++i) {
    EXPECT_EQ(old.arc(i).bike, fv::routing::BikeProvision::kNone) << "arc " << i;
    EXPECT_EQ(old.arc(i).lanes, 0) << "arc " << i;
    EXPECT_EQ(old.arc(i).target, g.arc(i).target) << "arc " << i;
    EXPECT_EQ(old.arc(i).speed_kph, g.arc(i).speed_kph) << "arc " << i;
  }
}

}  // namespace

// --- CR3: barrier nodes -----------------------------------------------------

// Main Street (201) runs 1-2-3-4-5 with a private gate at 2 and a bollard at
// 4; Stub (204) makes 3 a junction. Side Road (202) runs 5-6-7 through an
// untagged gate at 6, then Gate Lane (203) 7-8-9-10-11 through a gate barred
// to all but feet, and a kerb at 10. Branch Street (206) passes through a
// private gate at 12 where Spur (205) begins.
const char* kBarrierOsm = R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="33.8000000" lon="-84.4000000"/>
 <node id="2" lat="33.8000000" lon="-84.3990000">
  <tag k="barrier" v="gate"/><tag k="access" v="private"/>
 </node>
 <node id="3" lat="33.8000000" lon="-84.3980000"/>
 <node id="4" lat="33.8000000" lon="-84.3970000"><tag k="barrier" v="bollard"/></node>
 <node id="5" lat="33.8000000" lon="-84.3960000"/>
 <node id="6" lat="33.8010000" lon="-84.3960000"><tag k="barrier" v="gate"/></node>
 <node id="7" lat="33.8020000" lon="-84.3960000"/>
 <node id="8" lat="33.8020000" lon="-84.3970000">
  <tag k="barrier" v="lift_gate"/><tag k="access" v="no"/><tag k="foot" v="yes"/>
 </node>
 <node id="9" lat="33.8020000" lon="-84.3980000"/>
 <node id="10" lat="33.8020000" lon="-84.3990000"><tag k="barrier" v="kerb"/></node>
 <node id="11" lat="33.8020000" lon="-84.4000000"/>
 <node id="12" lat="33.8040000" lon="-84.3980000">
  <tag k="barrier" v="gate"/><tag k="access" v="private"/>
 </node>
 <node id="13" lat="33.8040000" lon="-84.3990000"/>
 <node id="14" lat="33.8040000" lon="-84.3970000"/>
 <node id="15" lat="33.8050000" lon="-84.3980000"/>
 <node id="16" lat="33.7990000" lon="-84.3980000"/>
 <way id="201">
  <nd ref="1"/><nd ref="2"/><nd ref="3"/><nd ref="4"/><nd ref="5"/>
  <tag k="highway" v="residential"/><tag k="name" v="Main Street"/>
 </way>
 <way id="204">
  <nd ref="3"/><nd ref="16"/><tag k="highway" v="residential"/>
 </way>
 <way id="202">
  <nd ref="5"/><nd ref="6"/><nd ref="7"/>
  <tag k="highway" v="residential"/><tag k="name" v="Side Road"/>
 </way>
 <way id="203">
  <nd ref="7"/><nd ref="8"/><nd ref="9"/><nd ref="10"/><nd ref="11"/>
  <tag k="highway" v="service"/><tag k="name" v="Gate Lane"/>
 </way>
 <way id="206">
  <nd ref="9"/><nd ref="13"/><nd ref="12"/><nd ref="14"/>
  <tag k="highway" v="residential"/><tag k="name" v="Branch Street"/>
 </way>
 <way id="205">
  <nd ref="12"/><nd ref="15"/>
  <tag k="highway" v="service"/><tag k="name" v="Spur"/>
 </way>
</osm>
)";

TEST(RoadGraphBarriers, ABarrierNodeSetsTheAccessOfTheArcsBesideIt) {
  const fs::path path = ScratchDir() / "barriers.osm";
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << kBarrierOsm;
  }
  RoadGraph g;
  fv::routing::RoadGraphBuildOptions options;
  options.include_non_driveable = true;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, options, &g, &stats).code, fv::kOk);

  // Gates 2, 8 and 12 and the bollard at 4 restrict someone; the plain gate
  // at 6 and the kerb at 10 do not, so they stay shape points.
  EXPECT_EQ(stats.barrier_nodes, 4);
  EXPECT_EQ(stats.barrier_branches, 1);  // 12: Branch Street passes, Spur ends
  // 1-2, 2-3, 3-4, 4-5, 7-8, 8-9, 12-15.
  EXPECT_EQ(stats.edges_at_barrier, 7);
  for (int64_t plain : {6, 10}) {
    for (uint32_t i = 0; i < g.node_count(); ++i) EXPECT_NE(g.node(i).osm_id, plain);
  }

  auto arc = [&](int64_t a, int64_t b) {
    const fv::routing::RoadArc* found = ArcBetween(g, NodeForOsmId(g, a), NodeForOsmId(g, b));
    EXPECT_NE(found, nullptr) << a << "->" << b;
    return found != nullptr ? *found : fv::routing::RoadArc{};
  };

  // A private gate prices both sides for every mode, both directions.
  for (auto ab : {std::make_pair(1, 2), std::make_pair(2, 1), std::make_pair(2, 3),
                  std::make_pair(3, 2)}) {
    const fv::routing::RoadArc a = arc(ab.first, ab.second);
    EXPECT_TRUE(a.motor_vehicle_private() && a.bicycle_private() && a.foot_private())
        << ab.first << "->" << ab.second;
    EXPECT_TRUE(a.motor_vehicle_allowed() && a.bicycle_allowed() && a.foot_allowed());
  }

  // A bollard bars cars only.
  for (auto ab : {std::make_pair(3, 4), std::make_pair(5, 4)}) {
    const fv::routing::RoadArc a = arc(ab.first, ab.second);
    EXPECT_FALSE(a.motor_vehicle_allowed());
    EXPECT_TRUE(a.bicycle_allowed());
    EXPECT_TRUE(a.foot_allowed());
    EXPECT_FALSE(a.bicycle_private());
  }

  // The plain gate is passable: Side Road is one untouched edge.
  const fv::routing::RoadArc side = arc(5, 7);
  EXPECT_EQ(side.flags & (fv::routing::kArcNoMotorVehicle | fv::routing::kArcNoBicycle |
                          fv::routing::kArcPrivateMotorVehicle),
            0);

  // access=no + foot=yes: a footpath through a closed gate.
  for (auto ab : {std::make_pair(7, 8), std::make_pair(9, 8)}) {
    const fv::routing::RoadArc a = arc(ab.first, ab.second);
    EXPECT_FALSE(a.motor_vehicle_allowed());
    EXPECT_FALSE(a.bicycle_allowed());
    EXPECT_TRUE(a.foot_allowed());
  }
  // The kerb is not a barrier to anyone.
  EXPECT_TRUE(arc(9, 11).bicycle_allowed());
  EXPECT_FALSE(arc(9, 11).bicycle_private());

  // The gate at 12 guards the Spur, not the street it stands on.
  EXPECT_TRUE(arc(12, 15).bicycle_private());
  EXPECT_FALSE(arc(9, 12).bicycle_private());
  EXPECT_FALSE(arc(12, 14).bicycle_private());
}

TEST(RoadGraphBarriers, IgnoringAccessIgnoresBarriers) {
  const fs::path path = ScratchDir() / "barriers-ignored.osm";
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << kBarrierOsm;
  }
  RoadGraph g;
  fv::routing::RoadGraphBuildOptions options;
  options.include_non_driveable = true;
  options.honor_access = false;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, options, &g, &stats).code, fv::kOk);
  EXPECT_EQ(stats.barrier_nodes, 0);
  EXPECT_EQ(stats.edges_at_barrier, 0);
  for (uint32_t i = 0; i < g.node_count(); ++i) EXPECT_NE(g.node(i).osm_id, 2);
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    EXPECT_EQ(g.arc(i).flags & (fv::routing::kArcNoBicycle | fv::routing::kArcNoFoot |
                                fv::routing::kArcNoMotorVehicle |
                                fv::routing::kArcPrivateBicycle | fv::routing::kArcPrivateFoot |
                                fv::routing::kArcPrivateMotorVehicle),
              0)
        << "arc " << i;
  }
}

// Atlanta's own gates. Coronet Way NW is entered past a private gate at the
// public stub's end (69444466); the private service road off it starts at an
// untagged gate (5829097078). East Campbell Street is public with a private
// gate part way along (13625206981).
TEST(RoadGraphBarriers, AtlantaGates) {
  const std::string pbf = KiawahPath("atlanta.osm.pbf");
  if (!fs::exists(pbf)) GTEST_SKIP() << "no " << pbf;
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({pbf}, {}, &g, &stats).code, fv::kOk);
  EXPECT_GT(stats.barrier_nodes, 800);  // measured 905

  auto arcs_at = [&](int64_t osm_id) {
    std::vector<fv::routing::RoadArc> out;
    const uint32_t n = NodeForOsmId(g, osm_id);
    for (uint32_t a = g.arc_begin(n); a < g.arc_end(n); ++a) out.push_back(g.arc(a));
    return out;
  };

  const auto coronet = arcs_at(69444466);
  ASSERT_EQ(coronet.size(), 2u);
  for (const auto& a : coronet) EXPECT_TRUE(a.bicycle_private() && a.motor_vehicle_private());

  // The untagged gate adds nothing: the public one-way service road beside it
  // stays public, and the private road stays private on its own tags.
  int public_sides = 0;
  for (const auto& a : arcs_at(5829097078)) {
    if (!a.bicycle_private()) ++public_sides;
  }
  EXPECT_GE(public_sides, 1);

  const auto campbell = arcs_at(13625206981);
  ASSERT_EQ(campbell.size(), 2u);  // the gate split the street
  for (const auto& a : campbell) {
    EXPECT_TRUE(a.bicycle_private() && a.foot_private() && a.motor_vehicle_private());
    EXPECT_TRUE(a.bicycle_allowed());
  }
}

// --- CR4: signed bike routes ------------------------------------------------

// Way 501 (1-2) is in a regional and a national route; 502 (2-3) is a
// `forward` member of a local route; 503 (3-4) a `backward` member of a
// regional one; 504 (4-1) is in no route. The super-route (relation 904)
// names a relation and a way it does not otherwise carry, and only the way
// counts.
const char* kBikeRouteOsm = R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="33.8000000" lon="-84.4000000"/>
 <node id="2" lat="33.8000000" lon="-84.3900000"/>
 <node id="3" lat="33.8100000" lon="-84.3900000"/>
 <node id="4" lat="33.8100000" lon="-84.4000000"/>
 <way id="501"><nd ref="1"/><nd ref="2"/><tag k="highway" v="residential"/></way>
 <way id="502"><nd ref="2"/><nd ref="3"/><tag k="highway" v="residential"/></way>
 <way id="503"><nd ref="3"/><nd ref="4"/><tag k="highway" v="residential"/></way>
 <way id="504"><nd ref="4"/><nd ref="1"/><tag k="highway" v="residential"/></way>
 <relation id="901">
  <member type="way" ref="501" role=""/><member type="way" ref="503" role="backward"/>
  <tag k="type" v="route"/><tag k="route" v="bicycle"/><tag k="network" v="rcn"/>
 </relation>
 <relation id="902">
  <member type="way" ref="501" role=""/>
  <tag k="type" v="route"/><tag k="route" v="bicycle"/><tag k="network" v="ncn"/>
 </relation>
 <relation id="903">
  <member type="way" ref="502" role="forward"/>
  <tag k="type" v="route"/><tag k="route" v="bicycle"/>
 </relation>
 <relation id="905">
  <member type="way" ref="504" role=""/>
  <tag k="type" v="route"/><tag k="route" v="hiking"/>
 </relation>
 <relation id="904">
  <member type="relation" ref="901" role=""/>
  <tag k="type" v="route"/><tag k="route" v="bicycle"/><tag k="network" v="icn"/>
 </relation>
</osm>
)";

TEST(RoadGraphBikeRoutes, RelationsMarkTheirWaysPerDirection) {
  const fs::path path = ScratchDir() / "bike-routes.osm";
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << kBikeRouteOsm;
  }
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, {}, &g, &stats).code, fv::kOk);
  EXPECT_EQ(stats.bike_route_relations, 4);

  using fv::routing::BikeRoute;
  auto route = [&](int64_t a, int64_t b) {
    const fv::routing::RoadArc* arc = ArcBetween(g, NodeForOsmId(g, a), NodeForOsmId(g, b));
    EXPECT_NE(arc, nullptr) << a << "->" << b;
    return arc != nullptr ? arc->bike_route : BikeRoute::kNone;
  };
  EXPECT_EQ(route(1, 2), BikeRoute::kNational);  // the stronger of rcn and ncn
  EXPECT_EQ(route(2, 1), BikeRoute::kNational);
  EXPECT_EQ(route(2, 3), BikeRoute::kLocal);  // no network tag reads as local
  EXPECT_EQ(route(3, 2), BikeRoute::kNone);   // `forward` only
  EXPECT_EQ(route(3, 4), BikeRoute::kNone);   // `backward` only
  EXPECT_EQ(route(4, 3), BikeRoute::kRegional);
  EXPECT_EQ(route(4, 1), BikeRoute::kNone);  // a hiking route
  EXPECT_EQ(route(1, 4), BikeRoute::kNone);
  EXPECT_EQ(stats.arcs_bike_route_national, 2);
  EXPECT_EQ(stats.arcs_bike_route_regional, 1);
  EXPECT_EQ(stats.arcs_bike_route_local, 1);

  // Bits 7-8 of the attribute word survive a save and load.
  const fs::path saved = ScratchDir() / "bike-routes.fvroad";
  ASSERT_EQ(g.Save(saved.string()).code, fv::kOk);
  RoadGraph back;
  ASSERT_EQ(RoadGraph::Load(saved.string(), &back).code, fv::kOk);
  ASSERT_EQ(back.arc_count(), g.arc_count());
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    EXPECT_EQ(back.arc(i).bike_route, g.arc(i).bike_route) << "arc " << i;
    EXPECT_EQ(back.arc(i).bike, g.arc(i).bike) << "arc " << i;
    EXPECT_EQ(back.arc(i).lanes, g.arc(i).lanes) << "arc " << i;
  }

  fv::routing::RoadGraphBuildOptions off;
  off.bike_routes = false;
  RoadGraph plain;
  fv::routing::RoadGraphBuildStats plain_stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, off, &plain, &plain_stats).code,
            fv::kOk);
  EXPECT_EQ(plain_stats.bike_route_relations, 0);
  for (uint32_t i = 0; i < plain.arc_count(); ++i) {
    EXPECT_EQ(plain.arc(i).bike_route, BikeRoute::kNone);
  }
}

// --- CR5: surface, traffic signals and crossings -----------------------------

// A primary road 1-2-3-5-4 is crossed by residential streets at 2 (signal on
// the junction), 3 (signal on the approach node 13, ~11 m away) and 4 (no
// signal); 5 is a midblock signal ~90 m from either junction. Further north, a
// residential street crosses a dual carriageway (two primary ways ~14 m apart)
// at 20/21, both signalled, and again at 30/31 without signals.
const char* kSignalOsm = R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="33.8000000" lon="-84.4000000"/>
 <node id="2" lat="33.8000000" lon="-84.3980000"><tag k="highway" v="traffic_signals"/></node>
 <node id="3" lat="33.8000000" lon="-84.3960000"/>
 <node id="5" lat="33.8000000" lon="-84.3950000"><tag k="highway" v="traffic_signals"/></node>
 <node id="4" lat="33.8000000" lon="-84.3940000"/>
 <node id="10" lat="33.8020000" lon="-84.3980000"/>
 <node id="11" lat="33.7980000" lon="-84.3980000"/>
 <node id="12" lat="33.8020000" lon="-84.3960000"/>
 <node id="13" lat="33.8001000" lon="-84.3960000">
  <tag k="highway" v="crossing"/><tag k="crossing" v="traffic_signals"/></node>
 <node id="14" lat="33.7980000" lon="-84.3960000"/>
 <node id="15" lat="33.8020000" lon="-84.3940000"/>
 <node id="16" lat="33.7980000" lon="-84.3940000"/>
 <way id="701"><nd ref="1"/><nd ref="2"/><nd ref="3"/><nd ref="5"/><nd ref="4"/>
  <tag k="highway" v="primary"/><tag k="surface" v="moon_dust"/></way>
 <way id="702"><nd ref="10"/><nd ref="2"/><nd ref="11"/>
  <tag k="highway" v="residential"/><tag k="surface" v="gravel"/></way>
 <way id="703"><nd ref="12"/><nd ref="13"/><nd ref="3"/><nd ref="14"/>
  <tag k="highway" v="residential"/><tag k="surface" v="asphalt"/></way>
 <way id="704"><nd ref="15"/><nd ref="4"/><nd ref="16"/>
  <tag k="highway" v="residential"/><tag k="surface" v="compacted"/></way>

 <node id="20" lat="33.8100000" lon="-84.4000000"><tag k="highway" v="traffic_signals"/></node>
 <node id="21" lat="33.8101300" lon="-84.4000000"><tag k="highway" v="traffic_signals"/></node>
 <node id="22" lat="33.8090000" lon="-84.4000000"/>
 <node id="23" lat="33.8110000" lon="-84.4000000"/>
 <node id="24" lat="33.8100000" lon="-84.4010000"/>
 <node id="25" lat="33.8100000" lon="-84.3990000"/>
 <node id="26" lat="33.8101300" lon="-84.4010000"/>
 <node id="27" lat="33.8101300" lon="-84.3990000"/>
 <way id="706"><nd ref="22"/><nd ref="20"/><nd ref="21"/><nd ref="23"/>
  <tag k="highway" v="residential"/></way>
 <way id="707"><nd ref="24"/><nd ref="20"/><nd ref="25"/>
  <tag k="highway" v="primary"/><tag k="oneway" v="yes"/></way>
 <way id="708"><nd ref="27"/><nd ref="21"/><nd ref="26"/>
  <tag k="highway" v="primary"/><tag k="oneway" v="yes"/></way>

 <node id="30" lat="33.8100000" lon="-84.4100000"/>
 <node id="31" lat="33.8101300" lon="-84.4100000"/>
 <node id="32" lat="33.8090000" lon="-84.4100000"/>
 <node id="33" lat="33.8110000" lon="-84.4100000"/>
 <node id="34" lat="33.8100000" lon="-84.4110000"/>
 <node id="35" lat="33.8100000" lon="-84.4090000"/>
 <node id="36" lat="33.8101300" lon="-84.4110000"/>
 <node id="37" lat="33.8101300" lon="-84.4090000"/>
 <way id="716"><nd ref="32"/><nd ref="30"/><nd ref="31"/><nd ref="33"/>
  <tag k="highway" v="residential"/></way>
 <way id="717"><nd ref="34"/><nd ref="30"/><nd ref="35"/>
  <tag k="highway" v="primary"/><tag k="oneway" v="yes"/></way>
 <way id="718"><nd ref="37"/><nd ref="31"/><nd ref="36"/>
  <tag k="highway" v="primary"/><tag k="oneway" v="yes"/></way>
</osm>
)";

TEST(RoadGraphSignals, SignalsCrossingsAndSurface) {
  const fs::path path = ScratchDir() / "signals.osm";
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << kSignalOsm;
  }
  RoadGraph g;
  fv::routing::RoadGraphBuildStats stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, {}, &g, &stats).code, fv::kOk);
  EXPECT_EQ(stats.signal_nodes, 5);         // 2, 13, 5, 20, 21
  EXPECT_EQ(stats.signalled_junctions, 4);  // 2, 3 (from 13), 20, 21

  using fv::routing::RoadCrossing;
  using fv::routing::RoadSurface;
  auto arc = [&](int64_t a, int64_t b) -> fv::routing::RoadArc {
    const fv::routing::RoadArc* p = ArcBetween(g, NodeForOsmId(g, a), NodeForOsmId(g, b));
    EXPECT_NE(p, nullptr) << a << "->" << b;
    return p != nullptr ? *p : fv::routing::RoadArc{};
  };

  // A signal on the junction, and one on the approach, control the junction
  // for every arc into it.
  EXPECT_TRUE(arc(10, 2).signal);
  EXPECT_TRUE(arc(11, 2).signal);
  EXPECT_TRUE(arc(1, 2).signal);
  EXPECT_TRUE(arc(12, 3).signal);
  EXPECT_TRUE(arc(14, 3).signal);
  EXPECT_FALSE(arc(2, 10).signal);
  EXPECT_FALSE(arc(3, 12).signal);  // 13 is ~200 m from 12
  // The midblock signal at 5 is too far from 4 to control it; 4 -> 3 is
  // signalled by 13, not by 5.
  EXPECT_FALSE(arc(3, 4).signal);
  EXPECT_TRUE(arc(4, 3).signal);

  // At 4 the residential street meets the primary with no signal; the primary
  // itself meets nothing busier.
  EXPECT_EQ(arc(15, 4).crossing, RoadCrossing::kPrimary);
  EXPECT_EQ(arc(16, 4).crossing, RoadCrossing::kPrimary);
  EXPECT_EQ(arc(3, 4).crossing, RoadCrossing::kNone);
  EXPECT_EQ(arc(10, 2).crossing, RoadCrossing::kNone);  // signalled instead

  // Dual carriageway: the median arc is part of the junction just entered.
  EXPECT_TRUE(arc(22, 20).signal);
  EXPECT_FALSE(arc(20, 21).signal);
  EXPECT_FALSE(arc(21, 20).signal);
  EXPECT_TRUE(arc(23, 21).signal);
  EXPECT_EQ(arc(32, 30).crossing, RoadCrossing::kPrimary);
  EXPECT_EQ(arc(30, 31).crossing, RoadCrossing::kNone);
  EXPECT_EQ(arc(33, 31).crossing, RoadCrossing::kPrimary);
  EXPECT_EQ(arc(31, 30).crossing, RoadCrossing::kNone);
  // Leaving a junction carries the crossing its twin arrives with.
  EXPECT_EQ(arc(4, 15).crossing_from, RoadCrossing::kPrimary);
  EXPECT_EQ(arc(4, 3).crossing_from, RoadCrossing::kNone);
  EXPECT_EQ(arc(31, 33).crossing_from, RoadCrossing::kPrimary);
  EXPECT_EQ(arc(30, 31).crossing_from, RoadCrossing::kNone);

  EXPECT_EQ(arc(10, 2).surface, RoadSurface::kRough);
  EXPECT_EQ(arc(2, 10).surface, RoadSurface::kRough);
  EXPECT_EQ(arc(12, 3).surface, RoadSurface::kPaved);
  EXPECT_EQ(arc(15, 4).surface, RoadSurface::kCompacted);
  EXPECT_EQ(arc(1, 2).surface, RoadSurface::kUnknown);

  // Bits 9-15 of the attribute word survive a save and load.
  const fs::path saved = ScratchDir() / "signals.fvroad";
  ASSERT_EQ(g.Save(saved.string()).code, fv::kOk);
  RoadGraph back;
  ASSERT_EQ(RoadGraph::Load(saved.string(), &back).code, fv::kOk);
  ASSERT_EQ(back.arc_count(), g.arc_count());
  for (uint32_t i = 0; i < g.arc_count(); ++i) {
    EXPECT_EQ(back.arc(i).surface, g.arc(i).surface) << "arc " << i;
    EXPECT_EQ(back.arc(i).signal, g.arc(i).signal) << "arc " << i;
    EXPECT_EQ(back.arc(i).crossing, g.arc(i).crossing) << "arc " << i;
    EXPECT_EQ(back.arc(i).crossing_from, g.arc(i).crossing_from) << "arc " << i;
    EXPECT_EQ(back.arc(i).bike_route, g.arc(i).bike_route) << "arc " << i;
  }

  fv::routing::RoadGraphBuildOptions off;
  off.traffic_signals = false;
  RoadGraph plain;
  fv::routing::RoadGraphBuildStats plain_stats;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, off, &plain, &plain_stats).code,
            fv::kOk);
  EXPECT_EQ(plain_stats.signal_nodes, 0);
  EXPECT_EQ(plain.node_count(), g.node_count());  // a signal is never a vertex
  for (uint32_t i = 0; i < plain.arc_count(); ++i) {
    EXPECT_FALSE(plain.arc(i).signal);
    EXPECT_EQ(plain.arc(i).crossing, RoadCrossing::kNone);
  }
}

namespace {

/// Three roads beside a clip box: one inside, one crossing its east edge, one
/// wholly outside; and a beach polygon outside.
const char* kClipOsm = R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.6000000" lon="-80.1000000"/>
 <node id="2" lat="32.6000000" lon="-80.0900000"/>
 <node id="3" lat="32.6100000" lon="-80.0950000"/>
 <node id="4" lat="32.6100000" lon="-80.0500000"/>
 <node id="5" lat="32.6200000" lon="-80.0300000"/>
 <node id="6" lat="32.6200000" lon="-80.0200000"/>
 <node id="7" lat="32.6300000" lon="-80.0300000"/>
 <node id="8" lat="32.6400000" lon="-80.0300000"/>
 <way id="401">
  <nd ref="1"/><nd ref="2"/>
  <tag k="highway" v="residential"/><tag k="name" v="Inside"/>
 </way>
 <way id="402">
  <nd ref="3"/><nd ref="4"/>
  <tag k="highway" v="residential"/><tag k="name" v="Crossing"/>
 </way>
 <way id="403">
  <nd ref="5"/><nd ref="6"/>
  <tag k="highway" v="residential"/><tag k="name" v="Outside"/>
 </way>
 <way id="404">
  <nd ref="5"/><nd ref="7"/><nd ref="8"/><nd ref="5"/>
  <tag k="natural" v="beach"/>
 </way>
</osm>
)";

fs::path WriteClipFixture() {
  const fs::path path = ScratchDir() / "clip.osm";
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << kClipOsm;
  return path;
}

}  // namespace

// A clip keeps ways with any node in the box, whole, and drops the rest.
TEST(RoadGraphBuild, ClipKeepsWholeWaysThatTouchTheBox) {
  const fs::path path = WriteClipFixture();
  fv::routing::RoadGraphBuildOptions opts;
  opts.beaches = true;
  opts.clip = true;
  opts.clip_box = fv::GeoRect{{32.59, -80.11}, {32.615, -80.07}};
  RoadGraph g;
  fv::routing::RoadGraphBuildStats st;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, opts, &g, &st).code, fv::kOk);

  std::map<std::string, int> arcs;
  for (uint32_t i = 0; i < g.arc_count(); ++i) ++arcs[g.name(g.arc(i).name)];
  EXPECT_EQ(arcs.count("Inside"), 1u);
  EXPECT_EQ(arcs.count("Crossing"), 1u);
  EXPECT_EQ(arcs.count("Outside"), 0u);
  EXPECT_EQ(st.ways_clipped, 1);
  EXPECT_EQ(st.clip_nodes_inside, 3);
  EXPECT_EQ(st.beach_polygons, 0);
  // The crossing way keeps its far node, outside the box.
  EXPECT_LT(g.bounds().ur.lon, -80.04);
  EXPECT_GT(g.bounds().ur.lon, -80.06);

  // Unclipped, the same input keeps all three roads and the beach.
  opts.clip = false;
  RoadGraph all;
  ASSERT_EQ(fv::routing::BuildRoadGraph({path.string()}, opts, &all, &st).code, fv::kOk);
  EXPECT_GT(all.arc_count(), g.arc_count());
  EXPECT_EQ(st.beach_polygons, 1);
}

TEST(RoadGraphBuild, KeepGoingFalseInterruptsTheBuild) {
  const fs::path path = WriteClipFixture();
  fv::routing::RoadGraphBuildOptions opts;
  opts.keep_going = [] { return false; };
  RoadGraph g;
  EXPECT_EQ(fv::routing::BuildRoadGraph({path.string()}, opts, &g, nullptr).code, fv::kInterrupted);
}

// The Kiawah extract was cut from us-south with this box and complete_ways,
// so clipping it to the same box keeps the graph the unclipped build makes.
TEST(RoadGraphBuild, ClippingAnExtractToItsOwnBoxChangesNothing) {
  const std::string pbf = KiawahPath("kiawah.osm.pbf");
  if (!fs::exists(pbf)) GTEST_SKIP() << "no " << pbf;
  fv::routing::RoadGraphBuildOptions opts;
  opts.beaches = true;
  RoadGraph whole;
  ASSERT_EQ(fv::routing::BuildRoadGraph({pbf}, opts, &whole, nullptr).code, fv::kOk);
  opts.clip = true;
  opts.clip_box = fv::GeoRect{{32.55, -80.17}, {32.67, -79.97}};
  RoadGraph clipped;
  fv::routing::RoadGraphBuildStats st;
  ASSERT_EQ(fv::routing::BuildRoadGraph({pbf}, opts, &clipped, &st).code, fv::kOk);
  EXPECT_EQ(st.ways_clipped, 0);
  EXPECT_EQ(clipped.node_count(), whole.node_count());
  EXPECT_EQ(clipped.arc_count(), whole.arc_count());
}
