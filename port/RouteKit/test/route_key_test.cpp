// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * @file route_key_test.cpp
 * BuildRouteKey over the Kiawah and Atlanta style legends and rule files,
 * compared with golden dumps of the rows Pippin's map key listed. Set
 * FV_UPDATE_GOLDENS=1 to rewrite the goldens.
 */

#include "fv_route_key.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

namespace fv {
namespace {

const std::string kStyles = FV_ROUTE_KEY_STYLES_DIR;
const std::string kGoldens = FV_ROUTE_KEY_GOLDEN_DIR;

std::string Num(double v) {
  if (std::isnan(v)) return "nan";
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.9g", v);
  return buf;
}

/// The setting kind as Pippin's key names it; kFixed and uncosted rows have none.
const char* KindName(const std::optional<routing::CostTermKind>& kind) {
  if (!kind) return "none";
  switch (*kind) {
    case routing::CostTermKind::kClass: return "roadType";
    case routing::CostTermKind::kModifier: return "modifier";
    case routing::CostTermKind::kCondition: return "condition";
    case routing::CostTermKind::kFixed: return "none";
  }
  return "none";
}

std::string Join(const std::vector<std::string>& v) {
  std::string out;
  for (size_t i = 0; i < v.size(); ++i) out += (i ? "|" : "") + v[i];
  return out;
}

/// One line per field, so a golden diff names the field that moved.
std::string Dump(const std::vector<RouteKeyGroup>& key) {
  std::ostringstream o;
  for (const RouteKeyGroup& g : key) {
    o << "group " << g.title << " / " << g.subtitle << "\n";
    for (const RouteKeyRow& r : g.rows) {
      o << "  row " << r.id << "\n"
        << "    label " << r.label << "\n"
        << "    detail " << r.detail << "\n"
        << "    sentence " << r.sentence << "\n"
        << "    terms " << r.terms << "\n"
        << "    tier " << r.tier_word << " rank " << r.tier_rank << " factor "
        << Num(r.factor) << "\n"
        << "    setting " << r.setting_id << " kind " << KindName(r.setting_kind)
        << " locked " << (r.locked ? 1 : 0) << " reason " << r.lock_reason << "\n"
        << "    term_settings " << Join(r.term_setting_ids) << "\n"
        << "    stops " << Join(r.stop_words) << " stop " << r.stop << " default "
        << r.default_stop << "\n";
      for (const RouteKeyOnRoad& on : r.on_roads) {
        o << "    on_road " << on.label << " tier " << on.tier_word << " rank "
          << on.tier_rank << " factor " << Num(on.factor) << "\n";
      }
    }
  }
  return o.str();
}

struct KeyInputs {
  MapLibreStyleEngine style;
  std::shared_ptr<const routing::RouteRules> rules;
  const routing::RouteProfile* shipped = nullptr;
};

/// Loads `style_file` and `rules_file`; false when either is missing.
bool Load(const std::string& style_file, const std::string& rules_file, KeyInputs* in) {
  std::ifstream probe(style_file);
  if (!probe) return false;
  std::string error;
  if (!in->style.LoadFile(style_file, &error).ok()) {
    ADD_FAILURE() << style_file << ": " << error;
    return false;
  }
  if (!routing::RouteRules::Load(rules_file, &in->rules).ok()) return false;
  in->shipped = in->rules->Find("bicycle");
  return in->shipped != nullptr;
}

void ExpectGolden(const std::string& name, const std::string& dump) {
  const std::string path = kGoldens + "/" + name;
  const char* update = std::getenv("FV_UPDATE_GOLDENS");
  if (update != nullptr && std::string(update) == "1") {
    std::ofstream(path, std::ios::binary) << dump;
    return;
  }
  std::ifstream in(path, std::ios::binary);
  ASSERT_TRUE(in) << "missing golden " << path;
  std::stringstream golden;
  golden << in.rdbuf();
  EXPECT_EQ(golden.str(), dump) << name;
}

TEST(RouteKeyTest, KiawahMatchesGolden) {
  KeyInputs in;
  if (!Load(kStyles + "/osm-beach-style.json", FV_ROUTE_RULES_FILE, &in))
    GTEST_SKIP() << "Kiawah style or rules missing";
  const auto key = BuildRouteKey(in.style.legend(), in.shipped, in.shipped, "Bike Kiawah");
  ASSERT_FALSE(key.empty());
  ExpectGolden("route_key_kiawah.txt", Dump(key));
}

TEST(RouteKeyTest, AtlantaMatchesGolden) {
  KeyInputs in;
  if (!Load(kStyles + "/atlanta-streets.json", FV_ROUTE_CITY_RULES_FILE, &in))
    GTEST_SKIP() << "Atlanta style or rules missing";
  const auto key = BuildRouteKey(in.style.legend(), in.shipped, in.shipped, "Pippin");
  ASSERT_FALSE(key.empty());
  ExpectGolden("route_key_atlanta.txt", Dump(key));
}

// A rider's adjustments move `stop` off `default_stop`; lock state stays the shipped one.
TEST(RouteKeyTest, AdjustedAtlantaMatchesGolden) {
  KeyInputs in;
  if (!Load(kStyles + "/atlanta-streets.json", FV_ROUTE_CITY_RULES_FILE, &in))
    GTEST_SKIP() << "Atlanta style or rules missing";
  routing::RouteProfile adjusted;
  const routing::ProfileOverrides overrides = {
      {"classes.secondary", 8.0},
      {"classes.tertiary", routing::kClassExcluded},
      {"bike_lane_factor.lane", 0.45},
  };
  ASSERT_TRUE(routing::ApplyOverrides(*in.shipped, overrides, &adjusted).ok());
  const auto key = BuildRouteKey(in.style.legend(), &adjusted, in.shipped, "Pippin");
  ExpectGolden("route_key_atlanta_adjusted.txt", Dump(key));
}

TEST(RouteKeyTest, NoProfileGivesLabelsOnly) {
  KeyInputs in;
  if (!Load(kStyles + "/osm-beach-style.json", FV_ROUTE_RULES_FILE, &in))
    GTEST_SKIP() << "Kiawah style or rules missing";
  const auto key = BuildRouteKey(in.style.legend(), nullptr, nullptr, "Bike Kiawah");
  ASSERT_EQ(key.size(), in.style.legend().size());
  for (size_t g = 0; g < key.size(); ++g) {
    ASSERT_EQ(key[g].rows.size(), in.style.legend()[g].entries.size());
    for (size_t i = 0; i < key[g].rows.size(); ++i) {
      const RouteKeyRow& r = key[g].rows[i];
      EXPECT_EQ(r.label, in.style.legend()[g].entries[i].label);
      EXPECT_TRUE(r.sentence.empty());
      EXPECT_TRUE(r.tier_word.empty());
      EXPECT_EQ(r.tier_rank, -1);
      EXPECT_TRUE(std::isnan(r.factor));
      EXPECT_FALSE(r.setting_kind.has_value());
      EXPECT_TRUE(r.on_roads.empty());
    }
  }
}

}  // namespace
}  // namespace fv
