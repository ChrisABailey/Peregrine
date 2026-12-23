// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// pippin::PackStore: the bundled pack, installed packs and the active choice.

#include "PPPackStore.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <regex>
#include <vector>
#include <filesystem>
#include <fstream>
#include <string>

#include "fv_pack_manifest.h"

namespace fs = std::filesystem;

namespace {

/// A fresh, empty directory under the system temp dir, removed on destruction.
class TempDir {
 public:
  TempDir() {
    static std::atomic<int> n{0};
    path_ = fs::temp_directory_path() /
            ("pp_pack_store_" + std::to_string(::getpid()) + "_" + std::to_string(n++));
    fs::remove_all(path_);
    fs::create_directories(path_);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
  const fs::path& path() const { return path_; }

 private:
  fs::path path_;
};

void WriteFile(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << text;
}

/// A minimal pack: pippin.ini and a manifest with `id` and `name`.
void MakePack(const fs::path& dir, const std::string& id, const std::string& name) {
  WriteFile(dir / "pippin.ini", "[pippin]\n");
  fv::pack::PackManifest m;
  m.id = id;
  m.name = name;
  ASSERT_TRUE(fv::pack::WriteManifest(dir.string(), &m).ok());
}

TEST(PackStore, BundledWithoutManifestIsActiveByDefault) {
  TempDir tmp;
  WriteFile(tmp.path() / "Data/pippin.ini", "[pippin]\n");
  pippin::PackStore store((tmp.path() / "Packs").string(), (tmp.path() / "Data").string());
  const auto active = store.Active();
  EXPECT_TRUE(active.bundled);
  EXPECT_EQ(active.id, "bundled");
  EXPECT_EQ(active.dir, (tmp.path() / "Data").string());
  EXPECT_TRUE(store.Installed().empty());
}

TEST(PackStore, BundledManifestNamesIt) {
  TempDir tmp;
  MakePack(tmp.path() / "Data", "kiawah", "Kiawah Island");
  pippin::PackStore store((tmp.path() / "Packs").string(), (tmp.path() / "Data").string());
  EXPECT_EQ(store.Bundled().id, "kiawah");
  EXPECT_EQ(store.Bundled().name, "Kiawah Island");
}

TEST(PackStore, InstalledSkipsIncompleteAndSortsByName) {
  TempDir tmp;
  const fs::path root = tmp.path() / "Packs";
  MakePack(root / "b", "tampa", "Tampa");
  MakePack(root / "a", "atl", "Atlanta");
  WriteFile(root / "no-manifest/pippin.ini", "[pippin]\n");
  MakePack(root / "no-ini", "x", "X");
  fs::remove(root / "no-ini/pippin.ini");
  WriteFile(root / "stray.txt", "");
  pippin::PackStore store(root.string(), "");
  const auto packs = store.Installed();
  ASSERT_EQ(packs.size(), 2u);
  EXPECT_EQ(packs[0].id, "atl");
  EXPECT_EQ(packs[1].id, "tampa");
  EXPECT_FALSE(packs[0].bundled);
  EXPECT_EQ(packs[0].dir, (root / "a").string());
}

TEST(PackStore, SetActiveSwitchesAndBundledClears) {
  TempDir tmp;
  const fs::path root = tmp.path() / "Packs";
  WriteFile(tmp.path() / "Data/pippin.ini", "[pippin]\n");
  MakePack(root / "atlanta", "atl", "Atlanta");
  pippin::PackStore store(root.string(), (tmp.path() / "Data").string());

  ASSERT_TRUE(store.SetActive("atl").ok());
  EXPECT_EQ(store.Active().id, "atl");
  EXPECT_EQ(store.Active().dir, (root / "atlanta").string());

  // An unknown id is refused and the choice stands.
  EXPECT_EQ(store.SetActive("nowhere").code, fv::kNotFound);
  EXPECT_EQ(store.Active().id, "atl");

  ASSERT_TRUE(store.SetActive("bundled").ok());
  EXPECT_TRUE(store.Active().bundled);
  EXPECT_FALSE(fs::exists(root / "active"));
}

TEST(PackStore, RemovedActivePackFallsBackToBundled) {
  TempDir tmp;
  const fs::path root = tmp.path() / "Packs";
  MakePack(root / "atlanta", "atl", "Atlanta");
  pippin::PackStore store(root.string(), "");
  ASSERT_TRUE(store.SetActive("atl").ok());
  fs::remove_all(root / "atlanta");
  EXPECT_TRUE(store.Active().bundled);
}

TEST(PackStore, DataDirKeepsBundledAtDocumentsRoot) {
  pippin::PackEntry bundled;
  bundled.id = "kiawah";
  bundled.bundled = true;
  EXPECT_EQ(pippin::PackStore::DataDir(bundled, "/docs"), "/docs");

  pippin::PackEntry installed;
  installed.id = "atl";
  EXPECT_EQ(pippin::PackStore::DataDir(installed, "/docs"), "/docs/Packs/atl");
  installed.id = "../up/and away";
  EXPECT_EQ(pippin::PackStore::DataDir(installed, "/docs"), "/docs/Packs/.._up_and_away");
  installed.id = "..";
  EXPECT_EQ(pippin::PackStore::DataDir(installed, "/docs"), "/docs/Packs/pack");
}

/// A pack that passes ValidatePack: bounds, and the three required ini keys
/// naming files in the pack. Files written into `dir` beforehand are listed.
void MakeValidPack(const fs::path& dir, const std::string& id, const std::string& name) {
  WriteFile(dir / "pippin.ini",
            "[pippin]\nmbtiles = a.mbtiles\n[routing]\ngraph = a.fvroad\n"
            "[osm]\nstyle = style.json\n");
  WriteFile(dir / "a.mbtiles", "tiles");
  WriteFile(dir / "a.fvroad", "graph");
  WriteFile(dir / "style.json", "{}");
  fv::pack::PackManifest m;
  m.id = id;
  m.name = name;
  m.bounds = {-84.5, 33.6, -84.2, 33.9};
  ASSERT_TRUE(fv::pack::WriteManifest(dir.string(), &m).ok());
}

/// A bundled pack at `tmp/Data` with manifest id "kiawah", and a store
/// rooted at `tmp/Packs`.
pippin::PackStore MakeStore(const TempDir& tmp) {
  MakePack(tmp.path() / "Data", "kiawah", "Kiawah");
  return pippin::PackStore((tmp.path() / "Packs").string(), (tmp.path() / "Data").string());
}

/// Builds a pack at `tmp/src/<id>` and zips it to `tmp/<id>.pippinpack`.
fs::path MakePackZip(const TempDir& tmp, const std::string& id, const std::string& name) {
  const fs::path src = tmp.path() / "src" / id;
  WriteFile(src / "notes.txt", "pack " + id);
  MakeValidPack(src, id, name);
  const fs::path zip = tmp.path() / (id + ".pippinpack");
  EXPECT_TRUE(fv::pack::WritePackZip(src.string(), zip.string()).ok());
  return zip;
}

/// Lists `root`'s entries, so a test can see nothing was left behind.
std::vector<std::string> Listing(const fs::path& root) {
  std::vector<std::string> names;
  std::error_code ec;
  for (const auto& item : fs::directory_iterator(root, ec))
    names.push_back(item.path().filename().string());
  std::sort(names.begin(), names.end());
  return names;
}

TEST(PackStoreImport, InstallsAndActivates) {
  TempDir tmp;
  auto store = MakeStore(tmp);
  const fs::path zip = MakePackZip(tmp, "org.peregrine.pack.atlanta", "Atlanta");
  double last = 0;
  pippin::PackEntry entry;
  ASSERT_TRUE(store.Import(zip.string(), &entry, nullptr, [&](double f) {
                last = f;
                return true;
              }).ok());
  EXPECT_DOUBLE_EQ(last, 1.0);
  EXPECT_EQ(entry.id, "org.peregrine.pack.atlanta");
  EXPECT_EQ(entry.name, "Atlanta");
  EXPECT_EQ(entry.dir, (tmp.path() / "Packs/org.peregrine.pack.atlanta").string());
  EXPECT_EQ(Listing(tmp.path() / "Packs"), std::vector<std::string>{"org.peregrine.pack.atlanta"});
  // Importing does not switch; the caller asks.
  EXPECT_TRUE(store.Active().bundled);
  ASSERT_TRUE(store.SetActive(entry.id).ok());
  EXPECT_EQ(store.Active().name, "Atlanta");
}

TEST(PackStoreImport, AcceptsPackInOneTopFolderAndDropsFinderLitter) {
  TempDir tmp;
  auto store = MakeStore(tmp);
  const fs::path outer = tmp.path() / "outer";
  WriteFile(outer / "Atlanta/notes.txt", "x");
  MakeValidPack(outer / "Atlanta", "atl", "Atlanta");
  WriteFile(outer / "Atlanta/.DS_Store", "finder");
  WriteFile(outer / "__MACOSX/Atlanta/._notes.txt", "finder");
  const fs::path zip = tmp.path() / "atl.pippinpack";
  ASSERT_TRUE(fv::pack::WritePackZip(outer.string(), zip.string()).ok());
  pippin::PackEntry entry;
  std::vector<std::string> problems;
  const fv::Status s = store.Import(zip.string(), &entry, &problems);
  ASSERT_TRUE(s.ok()) << s.message << " " << (problems.empty() ? "" : problems[0]);
  EXPECT_EQ(entry.id, "atl");
  EXPECT_FALSE(fs::exists(fs::path(entry.dir) / ".DS_Store"));
  EXPECT_EQ(Listing(tmp.path() / "Packs"), std::vector<std::string>{"atl"});
}

TEST(PackStoreImport, ReplacesAnInstalledPackWithTheSameId) {
  TempDir tmp;
  auto store = MakeStore(tmp);
  pippin::PackEntry entry;
  ASSERT_TRUE(store.Import(MakePackZip(tmp, "atl", "Atlanta").string(), &entry).ok());
  ASSERT_TRUE(store.SetActive("atl").ok());
  fs::remove_all(tmp.path() / "src");
  ASSERT_TRUE(store.Import(MakePackZip(tmp, "atl", "Atlanta 2").string(), &entry).ok());
  EXPECT_EQ(store.Installed().size(), 1u);
  EXPECT_EQ(store.Active().name, "Atlanta 2");
  EXPECT_EQ(Listing(tmp.path() / "Packs"), (std::vector<std::string>{"active", "atl"}));
}

TEST(PackStoreImport, RefusesWithReasonAndLeavesNothing) {
  TempDir tmp;
  auto store = MakeStore(tmp);
  pippin::PackEntry entry;

  WriteFile(tmp.path() / "junk.pippinpack", "this is not a zip");
  fv::Status s = store.Import((tmp.path() / "junk.pippinpack").string(), &entry);
  EXPECT_EQ(s.code, fv::kInvalidArg);
  EXPECT_NE(s.message.find("not a zip"), std::string::npos) << s.message;

  // A zip without pack.json.
  WriteFile(tmp.path() / "bare/readme.txt", "hi");
  ASSERT_TRUE(fv::pack::WritePackZip((tmp.path() / "bare").string(),
                                     (tmp.path() / "bare.zip").string()).ok());
  s = store.Import((tmp.path() / "bare.zip").string(), &entry);
  EXPECT_NE(s.message.find("no pack.json"), std::string::npos) << s.message;

  // The bundled pack's own id.
  s = store.Import(MakePackZip(tmp, "kiawah", "Kiawah").string(), &entry);
  EXPECT_NE(s.message.find("built into the app"), std::string::npos) << s.message;

  // A file changed after the manifest was written fails its hash.
  const fs::path src = tmp.path() / "src/bad";
  WriteFile(src / "notes.txt", "original");
  MakeValidPack(src, "bad", "Bad");
  WriteFile(src / "notes.txt", "tampered");
  ASSERT_TRUE(fv::pack::WritePackZip(src.string(), (tmp.path() / "bad.zip").string()).ok());
  std::vector<std::string> problems;
  s = store.Import((tmp.path() / "bad.zip").string(), &entry, &problems);
  EXPECT_EQ(s.code, fv::kInvalidArg);
  EXPECT_NE(s.message.find("damaged"), std::string::npos) << s.message;
  ASSERT_FALSE(problems.empty());
  EXPECT_NE(problems[0].find("notes.txt"), std::string::npos) << problems[0];

  // A newer manifest format.
  const fs::path newer = tmp.path() / "src/newer";
  MakeValidPack(newer, "newer", "Newer");
  {
    std::ifstream in(newer / "pack.json");
    std::string json((std::istreambuf_iterator<char>(in)), {});
    json = std::regex_replace(json, std::regex("\"format\":\\s*1"), "\"format\": 9");
    std::ofstream(newer / "pack.json", std::ios::trunc) << json;
  }
  ASSERT_TRUE(fv::pack::WritePackZip(newer.string(), (tmp.path() / "newer.zip").string()).ok());
  s = store.Import((tmp.path() / "newer.zip").string(), &entry);
  EXPECT_EQ(s.code, fv::kUnsupported) << s.message;

  EXPECT_TRUE(store.Installed().empty());
  EXPECT_TRUE(Listing(tmp.path() / "Packs").empty());
}

TEST(PackStoreImport, CancelLeavesNothing) {
  TempDir tmp;
  auto store = MakeStore(tmp);
  pippin::PackEntry entry;
  const fv::Status s = store.Import(MakePackZip(tmp, "atl", "Atlanta").string(), &entry, nullptr,
                                    [](double) { return false; });
  EXPECT_EQ(s.code, fv::kInterrupted);
  EXPECT_TRUE(Listing(tmp.path() / "Packs").empty());
}

TEST(PackStoreImport, StaleScratchFromAnotherProcessIsSwept) {
  TempDir tmp;
  auto store = MakeStore(tmp);
  WriteFile(tmp.path() / "Packs/.import-1-0/pack.json", "{}");
  pippin::PackEntry entry;
  ASSERT_TRUE(store.Import(MakePackZip(tmp, "atl", "Atlanta").string(), &entry).ok());
  EXPECT_EQ(Listing(tmp.path() / "Packs"), std::vector<std::string>{"atl"});
}

TEST(PackStoreRemove, RemovesAndFallsBackButNeverTheBundledPack) {
  TempDir tmp;
  auto store = MakeStore(tmp);
  pippin::PackEntry entry;
  ASSERT_TRUE(store.Import(MakePackZip(tmp, "atl", "Atlanta").string(), &entry).ok());
  ASSERT_TRUE(store.SetActive("atl").ok());

  EXPECT_EQ(store.Remove("kiawah").code, fv::kInvalidArg);
  EXPECT_EQ(store.Remove("nowhere").code, fv::kNotFound);
  ASSERT_TRUE(store.Remove("atl").ok());
  EXPECT_TRUE(store.Installed().empty());
  EXPECT_TRUE(store.Active().bundled);
  EXPECT_TRUE(Listing(tmp.path() / "Packs").empty());
}

}  // namespace
