// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_tilemaker.h"

#include <cstdlib>
#include <filesystem>

#include "fv_pack_process.h"

#ifndef _WIN32
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace fv {
namespace pack {

namespace {

std::string Env(const char* name) {
  const char* v = std::getenv(name);
  return v ? std::string(v) : std::string();
}

bool Executable(const fs::path& p) {
  std::error_code ec;
  if (!fs::is_regular_file(p, ec)) return false;
#ifdef _WIN32
  return true;
#else
  return access(p.c_str(), X_OK) == 0;
#endif
}

std::string Absolute(const std::string& p) {
  std::error_code ec;
  const fs::path a = fs::absolute(p, ec);
  return ec ? p : a.lexically_normal().string();
}

}  // namespace

Status FindTilemaker(const std::string& explicit_path, std::string* out) {
  if (!explicit_path.empty()) {
    if (!Executable(explicit_path)) {
      return Status::Error(kNotFound, "tilemaker not found at " + explicit_path +
                                          " (the tilemaker option); fix the path or clear it");
    }
    *out = Absolute(explicit_path);
    return Status::Ok();
  }
  const std::string env = Env(kTilemakerEnv);
  if (!env.empty()) {
    if (!Executable(env)) {
      return Status::Error(kNotFound, std::string("tilemaker not found at ") + env + " (" +
                                          kTilemakerEnv + "); fix the path or unset it");
    }
    *out = Absolute(env);
    return Status::Ok();
  }
#ifdef _WIN32
  const char sep = ';';
  const char* names[] = {"tilemaker.exe"};
#else
  const char sep = ':';
  const char* names[] = {"tilemaker"};
#endif
  const std::string path = Env("PATH");
  size_t start = 0;
  while (start <= path.size()) {
    size_t end = path.find(sep, start);
    if (end == std::string::npos) end = path.size();
    const std::string dir = path.substr(start, end - start);
    if (!dir.empty()) {
      for (const char* n : names) {
        const fs::path p = fs::path(dir) / n;
        if (Executable(p)) {
          *out = p.string();
          return Status::Ok();
        }
      }
    }
    start = end + 1;
  }
  return Status::Error(kNotFound, std::string("tilemaker not found on PATH; choose it in Peregrine's "
                                              "Map Options > OpenStreetMap, or name it with "
                                              "fvpackbuild --tilemaker or ") +
                                      kTilemakerEnv);
}

std::string TilemakerResourcesDir(const std::string& explicit_dir, const std::string& binary) {
  if (!explicit_dir.empty()) return Absolute(explicit_dir);
  const std::string env = Env(kTilemakerDirEnv);
  if (!env.empty()) return Absolute(env);
  return fs::path(Absolute(binary)).parent_path().string();
}

std::vector<std::string> TilemakerArgs(const std::string& osm, const std::string& out_mbtiles,
                                       const PackBounds& bounds, const TilemakerRun& run) {
  // `--bbox=` with the equals sign: a leading minus is otherwise read as an option.
  return {"--input",   Absolute(osm),
          "--output",  Absolute(out_mbtiles),
          "--config",  Absolute(run.config),
          "--process", Absolute(run.process),
          "--bbox=" + bounds.ToString(),
          "--store",   Absolute((fs::path(run.scratch_dir) / "store").string())};
}

Status RunTilemaker(const std::string& osm, const std::string& out_mbtiles, const PackBounds& bounds,
                    const TilemakerRun& run, const std::function<bool()>& keep_going) {
#ifdef _WIN32
  (void)osm;
  (void)out_mbtiles;
  (void)bounds;
  (void)run;
  (void)keep_going;
  return Status::Error(kUnsupported, "tiles from .osm.pbf need tilemaker, which the Windows build "
                                     "does not run; cut an .mbtiles instead");
#else
  std::error_code ec;
  if (!fs::is_regular_file(osm, ec)) return Status::Error(kNotFound, "tile source not found: " + osm);
  if (run.config.empty() || !fs::is_regular_file(run.config, ec)) {
    return Status::Error(kNotFound, "tilemaker config not found: " + run.config);
  }
  if (run.process.empty() || !fs::is_regular_file(run.process, ec)) {
    return Status::Error(kNotFound, "tilemaker profile not found: " + run.process);
  }
  std::string binary;
  Status st = FindTilemaker(run.binary, &binary);
  if (!st.ok()) return st;
  const std::string cwd = TilemakerResourcesDir(run.resources_dir, binary);
  if (!fs::is_directory(cwd, ec)) {
    return Status::Error(kNotFound, "tilemaker resources directory not found: " + cwd +
                                        " (the tilemaker dir option or " + kTilemakerDirEnv + ")");
  }
  fs::create_directories(fs::path(run.scratch_dir) / "store", ec);
  if (ec) return Status::Error(kIoError, "cannot create " + run.scratch_dir + ": " + ec.message());

  std::vector<std::string> argv = {binary};
  for (std::string& a : TilemakerArgs(osm, out_mbtiles, bounds, run)) argv.push_back(std::move(a));
  ProcessResult result;
  st = RunProcess(argv, cwd, keep_going, &result);
  if (!st.ok()) return st;
  if (result.exit_code != 0) {
    std::string msg = result.signal != 0
                          ? "tilemaker " + binary + " stopped by signal " + std::to_string(result.signal)
                          : "tilemaker " + binary + " failed (exit " + std::to_string(result.exit_code) + ")";
    if (run.binary.empty() && Env(kTilemakerEnv).empty()) {
      msg += std::string(" (found on PATH; name another with the tilemaker option or ") +
             kTilemakerEnv + ")";
    }
    for (const std::string& line : result.tail) msg += "\n  " + line;
    return Status::Error(kIoError, msg);
  }
  if (!fs::is_regular_file(out_mbtiles, ec)) {
    return Status::Error(kIoError, "tilemaker exited without writing " + out_mbtiles);
  }
  return Status::Ok();
#endif
}

}  // namespace pack
}  // namespace fv
