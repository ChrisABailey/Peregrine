// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_job.h"

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

namespace fv {
namespace pack {
namespace {

const char* kJob = R"({
  "format": 1,
  "name": "Kiawah Island",
  "bounds": [-80.17, 32.55, -79.97, 32.67],
  "tiles": {"source": "../OSM/us-south.mbtiles", "maxzoom": 14},
  "graph": {"source": "/abs/kiawah.fvroad", "beach": true},
  "points": [{"source": "pts.gpkg", "layer": "shops", "fields": {"name": "Title"}},
             {"source": "more.geojson"}],
  "styles": {"light": "styles/light.json", "dark": "styles/dark.json"},
  "ini": {"set": {"search.initial_text": "Boardwalk", "routing.pick_radius_m": 30},
          "drop": ["wind"]},
  "extras": [{"source": "ride.gpx", "dest": "kiawah_cycle.gpx"}]
})";

TEST(PackJob, ParsesAndResolvesRelativePaths) {
  PackJob job;
  ASSERT_TRUE(ParsePackJob(kJob, "/repo/jobs", &job).ok());
  EXPECT_EQ(job.name, "Kiawah Island");
  EXPECT_DOUBLE_EQ(job.bounds.west, -80.17);
  EXPECT_DOUBLE_EQ(job.bounds.north, 32.67);
  EXPECT_EQ(job.tiles_source, "/repo/OSM/us-south.mbtiles");
  EXPECT_EQ(job.tiles_max_zoom, 14);
  EXPECT_EQ(job.tiles_min_zoom, -1);
  ASSERT_EQ(job.graph_sources.size(), 1u);
  EXPECT_EQ(job.graph_sources[0], "/abs/kiawah.fvroad");
  EXPECT_TRUE(job.graph_beach);
  ASSERT_EQ(job.points.size(), 2u);
  EXPECT_EQ(job.points[0].path, "/repo/jobs/pts.gpkg");
  EXPECT_EQ(job.points[0].layer, "shops");
  EXPECT_EQ(job.points[0].fields.at("name"), "Title");
  EXPECT_EQ(job.style_dark, "/repo/jobs/styles/dark.json");
  EXPECT_EQ(job.ini_set.at("search.initial_text"), "\"Boardwalk\"");
  EXPECT_EQ(job.ini_set.at("routing.pick_radius_m"), "30");
  EXPECT_EQ(job.ini_drop, std::vector<std::string>{"wind"});
  ASSERT_EQ(job.extras.size(), 1u);
  EXPECT_EQ(job.extras[0].dst, "kiawah_cycle.gpx");
  EXPECT_EQ(job.FileStem(), "kiawah-island");
  EXPECT_EQ(job.PackId(), "org.peregrine.pack.kiawah-island");
}

TEST(PackJob, BuildsTheGraphFromOsmWithElevationFolders) {
  PackJob job;
  ASSERT_TRUE(ParsePackJob(R"({"name": "Atlanta", "bounds": [-84.61, 33.67, -84.25, 33.97],
    "graph": {"source": ["a.osm.pbf", "b.osm"], "elevation": ["lidar", "/dem/dted"]}})",
                           "/repo/jobs", &job)
                  .ok());
  EXPECT_EQ(job.graph_sources, (std::vector<std::string>{"/repo/jobs/a.osm.pbf", "/repo/jobs/b.osm"}));
  EXPECT_EQ(job.elevation, (std::vector<std::string>{"/repo/jobs/lidar", "/dem/dted"}));
  EXPECT_TRUE(job.BuildsGraph());
  PackJob again;
  ASSERT_TRUE(ParsePackJob(PackJobToJson(job), "/elsewhere", &again).ok());
  EXPECT_EQ(again.graph_sources, job.graph_sources);
  EXPECT_EQ(again.elevation, job.elevation);

  job.graph_sources = {"/abs/k.FVROAD"};
  EXPECT_FALSE(job.BuildsGraph());
}

TEST(PackJob, RoundTripsThroughJson) {
  PackJob job;
  ASSERT_TRUE(ParsePackJob(kJob, "/repo/jobs", &job).ok());
  PackJob again;
  ASSERT_TRUE(ParsePackJob(PackJobToJson(job), "/elsewhere", &again).ok());
  EXPECT_EQ(PackJobToJson(again), PackJobToJson(job));
  EXPECT_EQ(again.ini_set, job.ini_set);
  EXPECT_EQ(again.points[0].fields, job.points[0].fields);
}

TEST(PackJob, RoundTripsTheNoaaTideFields) {
  PackJob job;
  ASSERT_TRUE(ParsePackJob(kJob, "/repo/jobs", &job).ok());
  EXPECT_FALSE(job.tides_noaa);
  EXPECT_TRUE(job.tides_station.empty());
  job.tides = "/data/tides.json";
  job.tides_noaa = true;
  job.tides_station = "8667062";
  const std::string text = PackJobToJson(job);
  EXPECT_NE(text.find("\"tides_noaa\": true"), std::string::npos) << text;
  EXPECT_NE(text.find("\"tides_station\": \"8667062\""), std::string::npos) << text;
  PackJob again;
  ASSERT_TRUE(ParsePackJob(text, "/elsewhere", &again).ok());
  EXPECT_TRUE(again.tides_noaa);
  EXPECT_EQ(again.tides_station, "8667062");
  EXPECT_EQ(again.tides, "/data/tides.json");  // kept so unchecking restores the file row
  EXPECT_EQ(PackJobToJson(again), text);
}

TEST(PackJob, AJobWithoutNoaaTidesIsWrittenAsBefore) {
  PackJob job;
  ASSERT_TRUE(ParsePackJob(kJob, "/repo/jobs", &job).ok());
  job.tides = "/data/tides.json";
  const std::string text = PackJobToJson(job);
  EXPECT_EQ(text.find("tides_noaa"), std::string::npos);
  EXPECT_EQ(text.find("tides_station"), std::string::npos);
  EXPECT_EQ(nlohmann::json::parse(text)["tides"], "/data/tides.json");
  PackJob again;
  ASSERT_TRUE(ParsePackJob(text, "/x", &again).ok());
  EXPECT_EQ(PackJobToJson(again), text);

  PackJob small;
  small.name = "A";
  small.bounds = PackBounds{-80.17, 32.55, -79.97, 32.67};
  small.tides = "/t.json";
  EXPECT_EQ(PackJobToJson(small),
            "{\n  \"bounds\": [\n    -80.17,\n    32.55,\n    -79.97,\n    32.67\n  ],\n"
            "  \"format\": 1,\n  \"name\": \"A\",\n  \"tides\": \"/t.json\"\n}\n");
}

// include_elevation is written only when off; the folders stay in the job either way.
TEST(PackJob, IncludeElevationIsWrittenOnlyWhenOff) {
  PackJob job;
  ASSERT_TRUE(ParsePackJob(kJob, "/repo/jobs", &job).ok());
  EXPECT_TRUE(job.include_elevation);
  job.elevation = {"/dem/lidar", "/dem/dted"};
  const std::string on = PackJobToJson(job);
  EXPECT_EQ(on.find("include_elevation"), std::string::npos) << on;

  job.include_elevation = false;
  const std::string off = PackJobToJson(job);
  EXPECT_EQ(nlohmann::json::parse(off)["include_elevation"], false) << off;
  PackJob again;
  ASSERT_TRUE(ParsePackJob(off, "/x", &again).ok());
  EXPECT_FALSE(again.include_elevation);
  EXPECT_EQ(again.elevation, job.elevation);
  EXPECT_EQ(PackJobToJson(again), off);
}

TEST(PackJob, RefusesBadBoundsAndMissingName) {
  PackJob job;
  EXPECT_EQ(ParsePackJob(R"({"name":"x","bounds":[1,2,0,3]})", "", &job).code, kInvalidArg);
  EXPECT_EQ(ParsePackJob(R"({"bounds":[0,0,1,1]})", "", &job).code, kInvalidArg);
  EXPECT_EQ(ParsePackJob(R"({"name":"x","bounds":[0,0,1]})", "", &job).code, kInvalidArg);
  EXPECT_EQ(ParsePackJob(R"({"format":2,"name":"x","bounds":[0,0,1,1]})", "", &job).code,
            kUnsupported);
  EXPECT_EQ(ParsePackJob("not json", "", &job).code, kInvalidArg);
}

TEST(PackJob, ParsesBoundsText) {
  PackBounds b;
  ASSERT_TRUE(ParseBounds("-80.17,32.55,-79.97,32.67", &b).ok());
  EXPECT_EQ(b.ToString(), "-80.170000,32.550000,-79.970000,32.670000");
  EXPECT_FALSE(ParseBounds("-80.17,32.55,-79.97", &b).ok());
  EXPECT_FALSE(ParseBounds("1,1,0,0", &b).ok());
  EXPECT_FALSE(ParseBounds("0,0,1,1,5", &b).ok());
}

}  // namespace
}  // namespace pack
}  // namespace fv
