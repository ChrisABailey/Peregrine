// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_tides.h"

#include <gtest/gtest.h>

#include <filesystem>

#include "fvkit/nav/tide.h"
#include "noaa_fixture.h"
#include "pack_test_util.h"

namespace fv {
namespace pack {
namespace {

namespace fs = std::filesystem;
using test::NoaaFixture;
using test::ReadFile;
using test::ScratchDir;

/** The tracked Kiawah job's area. */
PackBounds KiawahJobBounds() {
  PackJob job;
  EXPECT_TRUE(ReadPackJob(std::string(FV_REPO_ROOT) + "/port/apps/Pippin/packs/kiawah.ppjob", &job).ok());
  return job.bounds;
}

/** The tracked Atlanta job's area. */
PackBounds AtlantaJobBounds() {
  PackJob job;
  EXPECT_TRUE(ReadPackJob(std::string(FV_REPO_ROOT) + "/port/apps/Pippin/packs/atlanta.ppjob", &job).ok());
  return job.bounds;
}

std::string Expected() { return ReadFile(std::string(FV_NOAA_FIXTURES) + "/expected-8667062-2026.json"); }

TEST(PackTides, PrintsHeightsAsPythonReprDoes) {
  EXPECT_EQ(PythonFloatRepr(1.0), "1.0");
  EXPECT_EQ(PythonFloatRepr(-0.03), "-0.03");
  EXPECT_EQ(PythonFloatRepr(1.07), "1.07");
  EXPECT_EQ(PythonFloatRepr(0.0), "0.0");
  EXPECT_EQ(PythonFloatRepr(-0.0), "-0.0");
  EXPECT_EQ(PythonFloatRepr(32.6033), "32.6033");
  EXPECT_EQ(PythonFloatRepr(-80.1317), "-80.1317");
  EXPECT_EQ(PythonFloatRepr(0.0001), "0.0001");
  EXPECT_EQ(PythonFloatRepr(1e-05), "1e-05");
  EXPECT_EQ(PythonFloatRepr(1.5e-07), "1.5e-07");
  EXPECT_EQ(PythonFloatRepr(1e16), "1e+16");
  EXPECT_EQ(PythonFloatRepr(1e15), "1000000000000000.0");
  EXPECT_EQ(PythonFloatRepr(0.1 + 0.2), "0.30000000000000004");
  EXPECT_EQ(PythonFloatRepr(123.0), "123.0");
}

TEST(PackTides, NearestStationToKiawahIs8667062) {
  NoaaFixture noaa;
  TideStationChoice choice;
  ASSERT_TRUE(ResolveTideStation(KiawahJobBounds(), "", noaa.Options(), &choice).ok());
  EXPECT_EQ(choice.station.id, "8667062");
  EXPECT_EQ(choice.station.name, "Kiawah River Bridge");
  EXPECT_LT(choice.distance_km, kTideStationMaxKm);
  EXPECT_NEAR(choice.distance_km, 5.83, 0.01);
}

TEST(PackTides, AtlantaIsTooFarAndNamesTheNearestStation) {
  NoaaFixture noaa;
  TideStationChoice choice;
  const Status st = ResolveTideStation(AtlantaJobBounds(), "", noaa.Options(), &choice);
  EXPECT_EQ(st.code, kOutOfCoverage);
  EXPECT_NE(st.message.find("within 25 km"), std::string::npos) << st.message;
  EXPECT_NE(st.message.find("Purrysburg Landing, S.C. (8668701), 351.4 km"), std::string::npos) << st.message;
}

TEST(PackTides, AChosenStationSkipsTheDistanceCheckButMustExist) {
  NoaaFixture noaa;
  TideStationChoice choice;
  ASSERT_TRUE(ResolveTideStation(AtlantaJobBounds(), "8667062", noaa.Options(), &choice).ok());
  EXPECT_EQ(choice.station.id, "8667062");
  EXPECT_GT(choice.distance_km, 300.0);
  EXPECT_EQ(ResolveTideStation(KiawahJobBounds(), "9999999", noaa.Options(), &choice).code, kNotFound);
  EXPECT_EQ(ResolveTideStation(KiawahJobBounds(), "../x", noaa.Options(), &choice).code, kInvalidArg);
}

TEST(PackTides, WritesWhatFetchTidesPyWritesForTheSameReplies) {
  NoaaFixture noaa;
  std::string text;
  ASSERT_TRUE(FetchNoaaTides("8667062", 2026, 2026, noaa.Options(), &text).ok());
  EXPECT_EQ(noaa.requests(), 4u);  // three year chunks, then the station
  EXPECT_EQ(text, Expected());
  nav::TideTable table;
  ASSERT_TRUE(table.Parse(text).ok());
  EXPECT_EQ(table.station().id, "8667062");
  EXPECT_EQ(table.station().reference_id, "8665530");
}

TEST(PackTides, ThePackSpanIsThisUtcYearAndTheNextFour) {
  NoaaFixture noaa;
  int first = 0, last = 0;
  NoaaTideYears(noaa.Options(), &first, &last);
  EXPECT_EQ(first, 2026);
  EXPECT_EQ(last, 2030);
}

TEST(PackTides, ACachedTableAndStationListNeedNoNetwork) {
  ScratchDir dir;
  const std::string cache = dir / "tides";
  NoaaFixture noaa;
  TideStationChoice choice;
  std::string text;
  ASSERT_TRUE(ResolveTideStation(KiawahJobBounds(), "", noaa.Options(cache), &choice).ok());
  ASSERT_TRUE(FetchNoaaTides(choice.station.id, 2026, 2026, noaa.Options(cache), &text).ok());
  EXPECT_TRUE(fs::is_regular_file(cache + "/noaa-8667062-2026-2026.json"));

  NoaaTideOptions offline = noaa.Options(cache);
  offline.http = test::Offline();
  TideStationChoice again;
  ASSERT_TRUE(ResolveTideStation(KiawahJobBounds(), "", offline, &again).ok());
  EXPECT_EQ(again.station.id, "8667062");
  std::string cached;
  ASSERT_TRUE(FetchNoaaTides("8667062", 2026, 2026, offline, &cached).ok());
  EXPECT_EQ(cached, Expected());
  // Another span is not in the cache.
  EXPECT_FALSE(FetchNoaaTides("8667062", 2027, 2027, offline, &cached).ok());
}

TEST(PackTides, NoTransportIsAClearError) {
  NoaaTideOptions none;
  TideStationChoice choice;
  const Status st = ResolveTideStation(KiawahJobBounds(), "", none, &choice);
  EXPECT_EQ(st.code, kUnsupported);
  EXPECT_NE(st.message.find("no network transport"), std::string::npos) << st.message;
}

TEST(PackTides, ReportsNoaasOwnErrorMessage) {
  NoaaTideOptions o;
  o.http = [](const std::string&, std::string* body) {
    *body = R"({"error": {"message": "No Predictions data was found."}})";
    return Status::Ok();
  };
  o.request_delay_ms = 0;
  std::string text;
  const Status st = FetchNoaaTides("8667062", 2026, 2026, o, &text);
  EXPECT_FALSE(st.ok());
  EXPECT_NE(st.message.find("No Predictions data was found."), std::string::npos) << st.message;
}

}  // namespace
}  // namespace pack
}  // namespace fv
