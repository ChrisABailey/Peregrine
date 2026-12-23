// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_ini_schema.h"

#include <algorithm>
#include <set>

#include <gtest/gtest.h>

namespace fv {
namespace pack {
namespace {

class IniSchemaTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(ReadIniSchema(FV_PIPPIN_INI_SCHEMA, &schema_).ok());
    ASSERT_TRUE(ReadIniTemplateKeys(FV_PIPPIN_INI_TEMPLATE, &template_).ok());
    ASSERT_TRUE(ReadRuleProfiles(FV_ROUTE_RULES_FILE, &profiles_).ok());
  }

  IniSchema schema_;
  std::vector<IniTemplateKey> template_;
  std::vector<std::string> profiles_;
};

TEST_F(IniSchemaTest, EveryTemplateKeyIsInTheSchemaAndViceVersa) {
  std::set<std::string> in_template;
  for (const IniTemplateKey& k : template_) {
    EXPECT_TRUE(in_template.insert(k.key).second) << k.key << " appears twice in the template";
    const IniKeySpec* spec = schema_.Find(k.key);
    ASSERT_NE(spec, nullptr) << k.key << " is in pippin.ini but not the schema";
    EXPECT_EQ(spec->optional, k.commented)
        << k.key << ": optional keys, and only they, are commented out in the template";
  }
  for (const IniKeySpec& spec : schema_.keys) {
    EXPECT_TRUE(in_template.count(spec.key)) << spec.key << " is in the schema but not pippin.ini";
  }
  for (const std::string& key : schema_.untemplated) {
    EXPECT_FALSE(in_template.count(key)) << key << " is marked untemplated but is in pippin.ini";
  }
}

TEST_F(IniSchemaTest, TemplateValuesFitTheirSpecsAndMatchTheDefaults) {
  for (const IniTemplateKey& k : template_) {
    const IniKeySpec* spec = schema_.Find(k.key);
    ASSERT_NE(spec, nullptr) << k.key;
    Status st = CheckIniValue(*spec, k.literal, profiles_);
    EXPECT_TRUE(st.ok()) << st.message;
    if (spec->default_literal) {
      EXPECT_TRUE(SameIniValue(*spec, k.literal, *spec->default_literal))
          << k.key << ": template " << k.literal << ", schema default " << *spec->default_literal;
    }
  }
}

TEST_F(IniSchemaTest, PackKeysAreLabelledAndEveryPageHasKeys) {
  for (const IniKeySpec& spec : schema_.keys) {
    if (spec.tier != IniTier::kPack) continue;
    EXPECT_FALSE(spec.label.empty()) << spec.key;
  }
  for (const IniPage& page : schema_.pages) {
    EXPECT_FALSE(schema_.KeysOnPage(page.id).empty()) << page.id;
  }
}

TEST_F(IniSchemaTest, ProfileChoicesComeFromTheRulesFile) {
  EXPECT_NE(std::find(profiles_.begin(), profiles_.end(), "bicycle"), profiles_.end());
  EXPECT_NE(std::find(profiles_.begin(), profiles_.end(), "foot"), profiles_.end());
  const IniKeySpec* profile = schema_.Find("routing.profile");
  ASSERT_NE(profile, nullptr);
  EXPECT_TRUE(CheckIniValue(*profile, "\"foot\"", profiles_).ok());
  EXPECT_FALSE(CheckIniValue(*profile, "\"skateboard\"", profiles_).ok());
}

TEST_F(IniSchemaTest, CheckRefusesValuesOutsideTheSpec) {
  const IniKeySpec* size = schema_.Find("movingmap.size_px");
  ASSERT_NE(size, nullptr);
  EXPECT_TRUE(CheckIniValue(*size, "24").ok());
  EXPECT_FALSE(CheckIniValue(*size, "40").ok());
  EXPECT_FALSE(CheckIniValue(*size, "20.5").ok());

  const IniKeySpec* scale = schema_.Find("search.frame_min_scale");
  ASSERT_NE(scale, nullptr);
  EXPECT_TRUE(CheckIniValue(*scale, "5000").ok());
  EXPECT_FALSE(CheckIniValue(*scale, "3000").ok());

  const IniKeySpec* symbol = schema_.Find("movingmap.symbol");
  ASSERT_NE(symbol, nullptr);
  EXPECT_TRUE(CheckIniValue(*symbol, "\"fv.ownship\"").ok());
  EXPECT_FALSE(CheckIniValue(*symbol, "fv.ownship").ok());
  EXPECT_FALSE(CheckIniValue(*symbol, "\"fv.boat\"").ok());

  const IniKeySpec* visible = schema_.Find("points.visible");
  ASSERT_NE(visible, nullptr);
  EXPECT_FALSE(CheckIniValue(*visible, "yes").ok());

  const IniKeySpec* tiles = schema_.Find("pippin.mbtiles");
  ASSERT_NE(tiles, nullptr);
  EXPECT_TRUE(CheckIniValue(*tiles, "\"tiles/a.mbtiles\"").ok());
  EXPECT_FALSE(CheckIniValue(*tiles, "\"/Users/x/a.mbtiles\"").ok());
  EXPECT_FALSE(CheckIniValue(*tiles, "\"../a.mbtiles\"").ok());

  const IniKeySpec* bounds = schema_.Find("pippin.home_bounds");
  ASSERT_NE(bounds, nullptr);
  EXPECT_FALSE(CheckIniValue(*bounds, "\"-79,32,-80,33\"").ok());
}

TEST(IniSchema, SameValueComparesNumbersNotText) {
  IniKeySpec real;
  real.key = "a.b";
  real.type = IniType::kReal;
  EXPECT_TRUE(SameIniValue(real, "1.0", "1"));
  EXPECT_FALSE(SameIniValue(real, "1.0", "1.5"));
  IniKeySpec list;
  list.key = "a.c";
  list.type = IniType::kRealList;
  EXPECT_TRUE(SameIniValue(list, "1.0, 1.35", "1,1.35"));
  EXPECT_FALSE(SameIniValue(list, "1.0, 1.35", "1.0"));
}

TEST(IniSchema, ParseRefusesInconsistentEntries) {
  IniSchema s;
  EXPECT_FALSE(ParseIniSchema(R"({"format":1,"keys":[{"key":"a.b","tier":"pack","type":"bool"}]})", &s).ok())
      << "a pack key needs a page";
  EXPECT_FALSE(ParseIniSchema(
                   R"({"format":1,"keys":[{"key":"a.b","tier":"app","type":"int","default":1.5}]})", &s)
                   .ok())
      << "default of the wrong type";
  EXPECT_FALSE(ParseIniSchema(R"({"format":1,"keys":[{"key":"a.b","tier":"app","type":"bool"},
                                                       {"key":"a.b","tier":"app","type":"bool"}]})",
                              &s)
                   .ok())
      << "duplicate key";
  EXPECT_FALSE(ParseIniSchema(
                   R"({"format":1,"keys":[{"key":"a.b","tier":"app","type":"real","default":9,"max":5}]})",
                   &s)
                   .ok())
      << "default out of range";
}

}  // namespace
}  // namespace pack
}  // namespace fv
