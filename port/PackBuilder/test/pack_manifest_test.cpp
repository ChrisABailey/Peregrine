// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_manifest.h"

#include <gtest/gtest.h>

#include <algorithm>

#include "fv_pack_files.h"
#include "fv_pack_sha256.h"
#include "fv_zip_reader.h"
#include "pack_test_util.h"

namespace fv {
namespace pack {
namespace {

using test::ScratchDir;
using test::WriteFile;

bool Mentions(const std::vector<std::string>& problems, const std::string& text) {
  return std::any_of(problems.begin(), problems.end(),
                     [&](const std::string& p) { return p.find(text) != std::string::npos; });
}

/** A minimal valid pack: ini naming tiles, graph and one style with a sprite. */
void MakePack(const std::string& dir) {
  WriteFile(dir + "/pippin.ini",
            "[pippin]\nmbtiles = \"a.mbtiles\"\n[osm]\nstyle = \"style.json\"\n"
            "[routing]\ngraph = \"a.fvroad\"\n");
  WriteFile(dir + "/a.mbtiles", "tiles");
  WriteFile(dir + "/a.fvroad", "graph");
  WriteFile(dir + "/style.json", R"({"version":8,"sprite":"symbols/s","layers":[]})");
  WriteFile(dir + "/symbols/s.png", "png");
  WriteFile(dir + "/symbols/s.json", "{}");
  PackManifest m;
  m.id = "org.peregrine.pack.test";
  m.name = "Test";
  m.bounds = test::Kiawah();
  m.builder = "test";
  ASSERT_TRUE(WriteManifest(dir, &m).ok());
}

TEST(PackSha256, MatchesFipsVectors) {
  EXPECT_EQ(Sha256Hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  EXPECT_EQ(Sha256Hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  EXPECT_EQ(Sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  EXPECT_EQ(Sha256Hex(std::string(1000000, 'a')),
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST(PackManifest, WritesAndValidates) {
  ScratchDir dir;
  MakePack(dir.str());
  PackManifest m;
  ASSERT_TRUE(ReadManifest(dir.str(), &m).ok());
  EXPECT_EQ(m.id, "org.peregrine.pack.test");
  ASSERT_EQ(m.files.size(), 6u);
  EXPECT_EQ(m.files[0].path, "a.fvroad");
  EXPECT_EQ(m.files[0].size, 5u);
  EXPECT_EQ(m.files[0].sha256, Sha256Hex("graph"));
  std::vector<std::string> problems;
  EXPECT_TRUE(ValidatePack(dir.str(), ValidateOptions{}, &problems).ok());
  EXPECT_TRUE(problems.empty());
}

TEST(PackManifest, ReportsEveryKindOfDamage) {
  ScratchDir dir;
  MakePack(dir.str());
  WriteFile(dir / "a.fvroad", "GRAPH");               // same size, other bytes
  WriteFile(dir / "stray.txt", "x");                  // not listed
  std::filesystem::remove(dir / "symbols/s.json");    // half a sprite pair
  std::vector<std::string> problems;
  EXPECT_EQ(ValidatePack(dir.str(), ValidateOptions{}, &problems).code, kInvalidArg);
  EXPECT_TRUE(Mentions(problems, "contents differ: a.fvroad"));
  EXPECT_TRUE(Mentions(problems, "not in pack.json: stray.txt"));
  EXPECT_TRUE(Mentions(problems, "missing: symbols/s.json"));
  EXPECT_TRUE(Mentions(problems, "sprite symbols/s.json"));

  // Without hashing, a same-size change goes unseen.
  problems.clear();
  ValidateOptions fast;
  fast.check_hashes = false;
  ValidatePack(dir.str(), fast, &problems);
  EXPECT_FALSE(Mentions(problems, "contents differ"));
}

TEST(PackManifest, ReportsDanglingIniPaths) {
  ScratchDir dir;
  MakePack(dir.str());
  WriteFile(dir / "pippin.ini",
            "[pippin]\nmbtiles = \"a.mbtiles\"\n[osm]\nstyle = \"style.json\"\n"
            "[routing]\ngraph = \"b.fvroad\"\n[points]\nseed = \"p.fvpoints\"\n");
  PackManifest m;
  ASSERT_TRUE(ReadManifest(dir.str(), &m).ok());
  ASSERT_TRUE(WriteManifest(dir.str(), &m).ok());
  std::vector<std::string> problems;
  EXPECT_FALSE(ValidatePack(dir.str(), ValidateOptions{}, &problems).ok());
  EXPECT_TRUE(Mentions(problems, "routing.graph names b.fvroad"));
  EXPECT_TRUE(Mentions(problems, "points.seed names p.fvpoints"));
}

TEST(PackManifest, ZipRoundTripsThroughZipReader) {
  ScratchDir dir;
  MakePack(dir / "pack");
  WriteFile(dir / "pack/big.bin", std::string(300000, 'z'));
  PackManifest m;
  ASSERT_TRUE(ReadManifest(dir / "pack", &m).ok());
  ASSERT_TRUE(WriteManifest(dir / "pack", &m).ok());
  ASSERT_TRUE(WritePackZip(dir / "pack", dir / "pack.pippinpack").ok());

  ZipReader zip;
  ASSERT_TRUE(zip.Open(dir / "pack.pippinpack").ok());
  ASSERT_FALSE(zip.entries().empty());
  EXPECT_EQ(zip.entries()[0].name, "pack.json");
  ASSERT_TRUE(zip.ExtractAll(dir / "out").ok());
  std::vector<std::string> problems;
  EXPECT_TRUE(ValidatePack(dir / "out", ValidateOptions{}, &problems).ok());
  EXPECT_EQ(test::ReadFile(dir / "out/big.bin"), std::string(300000, 'z'));
}

TEST(PackFiles, IniTemplateSetsDropsAndRefusesUnknownKeys) {
  ScratchDir dir;
  WriteFile(dir / "t.ini",
            "# head\n[pippin]\n# the tiles\nmbtiles = \"old.mbtiles\"\n[tides]\nfile = \"t.json\"\n"
            "[wind]\nlat = 1\nlon = 2\n");
  ASSERT_TRUE(WritePackIni(dir / "t.ini", {{"pippin.mbtiles", "\"new.mbtiles\""}, {"tides.file", "\"x\""}},
                           {"tides", "wind.lon"}, dir / "out.ini")
                  .ok());
  EXPECT_EQ(test::ReadFile(dir / "out.ini"),
            "# head\n[pippin]\n# the tiles\nmbtiles = \"new.mbtiles\"\n[wind]\nlat = 1\n");
  Status st = WritePackIni(dir / "t.ini", {{"pippin.nope", "1"}}, {}, dir / "out.ini");
  EXPECT_EQ(st.code, kInvalidArg);
  EXPECT_NE(st.message.find("pippin.nope"), std::string::npos);
}

TEST(PackFiles, IniTemplateUncommentsAnOptionalKeyWhenSet) {
  ScratchDir dir;
  WriteFile(dir / "t.ini", "[beach]\n# The height.\n# walk_passable_below_m = 1.5\nfaces_deg = 167\n");
  ASSERT_TRUE(WritePackIni(dir / "t.ini", {}, {}, dir / "same.ini").ok());
  EXPECT_EQ(test::ReadFile(dir / "same.ini"), test::ReadFile(dir / "t.ini"));
  ASSERT_TRUE(WritePackIni(dir / "t.ini", {{"beach.walk_passable_below_m", "1.1"}}, {}, dir / "out.ini").ok());
  EXPECT_EQ(test::ReadFile(dir / "out.ini"),
            "[beach]\n# The height.\nwalk_passable_below_m = 1.1\nfaces_deg = 167\n");
}

TEST(PackFiles, StyleCopyBringsItsSpriteAndRewritesThePath) {
  ScratchDir dir;
  WriteFile(dir / "src/styles/x.json", R"({"version":8,"sprite":"../sheets/liberty","layers":[]})");
  WriteFile(dir / "src/sheets/liberty.png", "png");
  WriteFile(dir / "src/sheets/liberty.json", "{}");
  WriteFile(dir / "src/sheets/liberty@2x.png", "png2");
  WriteFile(dir / "src/sheets/liberty@2x.json", "{}");
  std::vector<std::string> written;
  ASSERT_TRUE(CopyStyle(dir / "src/styles/x.json", dir / "pack", "style.json", &written).ok());
  EXPECT_EQ(written.size(), 5u);
  EXPECT_TRUE(std::filesystem::exists(dir / "pack/symbols/liberty@2x.png"));
  EXPECT_NE(test::ReadFile(dir / "pack/style.json").find("\"sprite\": \"symbols/liberty\""),
            std::string::npos);

  WriteFile(dir / "src/styles/remote.json", R"({"version":8,"sprite":"https://x/y","layers":[]})");
  EXPECT_EQ(CopyStyle(dir / "src/styles/remote.json", dir / "pack", "r.json", nullptr).code,
            kUnsupported);
  WriteFile(dir / "src/styles/half.json", R"({"version":8,"sprite":"../sheets/half","layers":[]})");
  WriteFile(dir / "src/sheets/half.png", "png");
  EXPECT_EQ(CopyStyle(dir / "src/styles/half.json", dir / "pack", "h.json", nullptr).code, kNotFound);
}

}  // namespace
}  // namespace pack
}  // namespace fv
