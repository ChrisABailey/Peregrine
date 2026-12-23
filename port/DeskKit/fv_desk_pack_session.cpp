// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_desk_pack_session.cpp — reading a pack for a pack session.

#include "fv_desk_pack_session.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <set>
#include <vector>

#include "fv_pack_layers.h"
#include "fv_zip_reader.h"
#include "fvkit/settings.h"

namespace fv {
namespace desk {

namespace fs = std::filesystem;

namespace {

std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

}  // namespace

std::string MakePackScratchDir() {
  static std::atomic<unsigned> counter{0};
  std::error_code ec;
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  for (;;) {
    const fs::path dir = fs::temp_directory_path(ec) /
                         ("peregrine-pack-" + std::to_string(stamp) + "-" +
                          std::to_string(counter.fetch_add(1)));
    if (fs::create_directories(dir, ec)) return dir.string();
    if (ec) return std::string();
  }
}

Status ReadPack(const std::string& path, const std::string& scratch_dir, PackContents* out) {
  std::error_code ec;
  const fs::path p(path);
  if (!fs::exists(p, ec)) return Status::Error(kNotFound, "no pack at " + path);
  fs::path dir;
  if (fs::is_directory(p, ec)) {
    dir = p;
  } else if (p.filename() == pack::kManifestName) {
    dir = p.parent_path();
  } else if (Lower(p.extension().string()) == ".pippinpack") {
    if (scratch_dir.empty()) return Status::Error(kInvalidArg, "nowhere to extract " + path);
    ZipReader zip;
    Status st = zip.Open(path);
    if (!st.ok()) return st;
    dir = fs::path(scratch_dir) / "pack";
    fs::create_directories(dir, ec);
    st = zip.ExtractAll(dir.string());
    if (!st.ok()) return st;
  } else {
    return Status::Error(kInvalidArg, path + " is not a Pippin pack (a folder, pack.json or .pippinpack)");
  }
  dir = fs::absolute(dir, ec).lexically_normal();

  PackContents c;
  c.dir = dir.string();
  if (!pack::ReadManifest(c.dir, &c.manifest).ok())
    return Status::Error(kInvalidArg, path + " has no readable pack.json");
  Settings ini;
  if (!ini.Load((dir / pack::kIniName).string()).ok())
    return Status::Error(kInvalidArg, path + " has no readable pippin.ini");
  const std::vector<std::string> layer_files = pack::SplitLayerList(ini.GetString("layers.files", ""));
  pack::ValidateOptions vo;
  vo.check_hashes = false;
  std::vector<std::string> all_problems;
  const Status valid = pack::ValidatePack(c.dir, vo, &all_problems);
  // A broken layer is left out of the session; any other problem refuses the pack.
  std::vector<std::string> problems;
  std::set<std::string> bad_layers;
  for (const std::string& problem : all_problems) {
    const auto named = std::find_if(layer_files.begin(), layer_files.end(), [&](const std::string& rel) {
      return problem.find(rel) != std::string::npos;
    });
    if (named != layer_files.end() && problem.rfind("layers.hidden", 0) != 0) {
      bad_layers.insert(*named);
      c.problems.push_back("Layer " + *named + " skipped: " + problem);
    } else {
      problems.push_back(problem);
    }
  }
  if (!valid.ok() && !problems.empty()) {
    std::string text = "The pack at " + path + " is not valid:";
    for (size_t i = 0; i < problems.size() && i < 3; ++i) text += "\n" + problems[i];
    if (problems.size() > 3) text += "\n…";
    return Status::Error(kInvalidArg, text);
  }

  auto in_pack = [&](const char* key) {
    const std::string rel = ini.GetString(key);
    return rel.empty() ? std::string() : (dir / rel).lexically_normal().string();
  };
  c.mbtiles = in_pack("pippin.mbtiles");
  c.style = in_pack("osm.style");
  c.style_dark = in_pack("osm.style_dark");
  c.graph = in_pack("routing.graph");
  c.rules = in_pack("routing.rules");
  c.points = in_pack("points.seed");
  const std::vector<std::string> hidden = pack::SplitLayerList(ini.GetString("layers.hidden", ""));
  for (const std::string& rel : layer_files) {
    if (bad_layers.count(rel)) continue;
    PackLayer l;
    l.path = (dir / rel).lexically_normal().string();
    l.visible = std::find(hidden.begin(), hidden.end(), rel) == hidden.end();
    c.layers.push_back(std::move(l));
  }
  if (c.mbtiles.empty()) return Status::Error(kInvalidArg, path + " names no tiles (pippin.mbtiles)");
  if (!pack::ParseBounds(ini.GetString("pippin.home_bounds"), &c.home).ok()) c.home = c.manifest.bounds;
  *out = std::move(c);
  return Status::Ok();
}

}  // namespace desk
}  // namespace fv
