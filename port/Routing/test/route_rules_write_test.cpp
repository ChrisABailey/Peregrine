// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/** WriteAdjustedRules over the shipped rule file and small fixtures. */

#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>

#include "fv_route_rules.h"

namespace fv {
namespace routing {
namespace {

std::string ReadText(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream s;
  s << in.rdbuf();
  return s.str();
}

std::shared_ptr<const RouteRules> ParseOk(const std::string& text) {
  std::shared_ptr<const RouteRules> rules;
  const Status st = RouteRules::Parse(text, "<test>", &rules);
  EXPECT_TRUE(st.ok()) << st.message;
  return rules;
}

/** Expects every cost-bearing field of two profiles to match. */
void ExpectSameProfile(const RouteProfile& a, const RouteProfile& b) {
  SCOPED_TRACE(a.name);
  EXPECT_EQ(a.name, b.name);
  EXPECT_EQ(a.mode, b.mode);
  EXPECT_EQ(a.metric, b.metric);
  EXPECT_EQ(a.speed_source, b.speed_source);
  EXPECT_EQ(a.fixed_kph, b.fixed_kph);
  EXPECT_EQ(a.turn_restrictions, b.turn_restrictions);
  for (size_t i = 0; i < static_cast<size_t>(RoadClass::kCount); ++i) {
    EXPECT_EQ(a.class_weight[i], b.class_weight[i]) << "class " << i;
    EXPECT_EQ(a.class_kph[i], b.class_kph[i]) << "class " << i;
  }
  for (size_t i = 0; i < 4; ++i) {
    EXPECT_EQ(a.bike_lane_factor[i], b.bike_lane_factor[i]);
    EXPECT_EQ(a.bike_route_factor[i], b.bike_route_factor[i]);
    EXPECT_EQ(a.surface_factor[i], b.surface_factor[i]);
    EXPECT_EQ(a.crossing_seconds[i], b.crossing_seconds[i]);
  }
  EXPECT_EQ(a.private_penalty, b.private_penalty);
  EXPECT_EQ(a.toll_penalty, b.toll_penalty);
  EXPECT_EQ(a.ferry_penalty, b.ferry_penalty);
  EXPECT_EQ(a.golf_cartpath_penalty, b.golf_cartpath_penalty);
  EXPECT_EQ(a.golf_path_penalty, b.golf_path_penalty);
  EXPECT_EQ(a.beach_penalty, b.beach_penalty);
  EXPECT_EQ(a.beach_prefer_factor, b.beach_prefer_factor);
  EXPECT_EQ(a.speed_factor, b.speed_factor);
  EXPECT_EQ(a.signal_seconds, b.signal_seconds);
  EXPECT_EQ(a.key_locks, b.key_locks);
}

/** Every profile of `written` equals `shipped`'s with `adjustments` applied. */
void ExpectAdjusted(const RouteRules& shipped, const RouteRules& written,
                    const std::map<std::string, ProfileOverrides>& adjustments) {
  ASSERT_EQ(shipped.names().size(), written.names().size());
  EXPECT_EQ(shipped.default_profile_name(), written.default_profile_name());
  for (const std::string& name : shipped.names()) {
    const RouteProfile* got = written.Find(name);
    ASSERT_NE(got, nullptr) << name;
    RouteProfile want = *shipped.Find(name);
    const auto it = adjustments.find(name);
    if (it != adjustments.end()) ASSERT_TRUE(ApplyOverrides(want, it->second, &want).ok());
    ExpectSameProfile(*got, want);
  }
}

TEST(WriteAdjustedRules, NoAdjustmentsCopyTheTextUnchanged) {
  const std::string text = ReadText(FV_ROUTE_RULES_FILE);
  std::string out = "stale";
  ASSERT_TRUE(WriteAdjustedRules(text, {}, &out).ok());
  EXPECT_EQ(out, text);
}

TEST(WriteAdjustedRules, ShippedRulesReadBackAdjusted) {
  const std::string text = ReadText(FV_ROUTE_RULES_FILE);
  const auto shipped = ParseOk(text);
  ASSERT_NE(shipped, nullptr);
  // A class weight, a modifier factor, an exclusion of a class the profile
  // allows, a re-admitted excluded penalty, and a base profile others extend.
  const std::map<std::string, ProfileOverrides> adjustments = {
      {"bicycle",
       {{"classes.tertiary", 5.0},
        {"bike_lane_factor.lane", 0.5},
        {"classes.secondary", kClassExcluded},
        {"golf_cartpath_penalty", 3.0}}},
      {"car", {{"classes.service", 4.0}, {"toll_penalty", kClassExcluded}}},
      {"car_avoid_unpaved", {{"classes.track", 2.0}}},
  };
  std::string out;
  const Status st = WriteAdjustedRules(text, adjustments, &out);
  ASSERT_TRUE(st.ok()) << st.message;
  const auto written = ParseOk(out);
  ASSERT_NE(written, nullptr);
  ExpectAdjusted(*shipped, *written, adjustments);
  EXPECT_NE(out.find("\"exclude\""), std::string::npos);
}

TEST(WriteAdjustedRules, AProfileThatExtendsIsAdjustedInItsOwnObject) {
  const std::string text = R"({"version":1,"profiles":{
      "base":{"mode":"bicycle","speed":{"source":"fixed","kph":12},
              "unlisted_classes":"exclude",
              "classes":{"residential":1.0,"track":2.0},"bike_lane_factor":{"lane":0.8}},
      "derived":{"extends":"base","classes":{"track":3.0}},
      "grandchild":{"extends":"derived","metric":"distance"}}})";
  const auto shipped = ParseOk(text);
  for (const std::map<std::string, ProfileOverrides>& adjustments :
       std::vector<std::map<std::string, ProfileOverrides>>{
           {{"derived", {{"classes.residential", 4.0}, {"bike_lane_factor.lane", 0.6}}}},
           {{"base", {{"classes.track", 0.5}, {"surface_factor.rough", 2.0}}}},
           {{"base", {{"classes.track", 0.5}}}, {"grandchild", {{"classes.track", 7.0}}}}}) {
    std::string out;
    const Status st = WriteAdjustedRules(text, adjustments, &out);
    ASSERT_TRUE(st.ok()) << st.message;
    ExpectAdjusted(*shipped, *ParseOk(out), adjustments);
  }
}

TEST(WriteAdjustedRules, RefusesAnUnknownProfileOrARejectedOverride) {
  const std::string text = ReadText(FV_ROUTE_RULES_FILE);
  std::string out = "untouched";
  EXPECT_EQ(WriteAdjustedRules(text, {{"unicycle", {{"classes.path", 2.0}}}}, &out).code, kNotFound);
  EXPECT_EQ(WriteAdjustedRules(text, {{"bicycle", {{"classes.nowhere", 2.0}}}}, &out).code,
            kInvalidArg);
  EXPECT_EQ(WriteAdjustedRules(text, {{"bicycle", {{"bike_lane_factor.lane", kClassExcluded}}}},
                               &out).code,
            kInvalidArg);
  EXPECT_EQ(out, "untouched");
}

}  // namespace
}  // namespace routing
}  // namespace fv
