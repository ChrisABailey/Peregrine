// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "app_paths.h"

#include <cstdlib>
#include <filesystem>
#include <system_error>

#include "fv_desk_python_plugin.h"

namespace fs = std::filesystem;

namespace peregrine {
namespace {

/// `relative` resolved against the executable's directory, or an empty path
/// when nothing exists there.
fs::path FromExecutable(const fs::path& relative) {
  std::error_code ec;
  const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  if (ec) return {};
  const fs::path p = (exe.parent_path() / relative).lexically_normal();
  return fs::exists(p, ec) ? p : fs::path();
}

/// The directory `name` of the installed data, or an empty path.
fs::path InstalledData(const char* name) {
  return FromExecutable(fs::path(PEREGRINE_DATA_FROM_BIN) / name);
}

}  // namespace

std::string AppDataDirectory() {
  const fs::path tables = InstalledData("geotrans");
  if (!tables.empty()) return tables.parent_path().string();
  return FromExecutable(PEREGRINE_DATA_FROM_BUILD).string();
}

void UseBuildTreePythonBridge() {
  if (!InstalledData("packages").empty()) return;
  const fs::path bridge = FromExecutable(PEREGRINE_BRIDGE_FROM_BUILD);
  if (!bridge.empty()) fv::desk::SetPythonBridgeLocation(bridge.string());
}

std::string SystemPackagesDirectory() {
  const fs::path installed = InstalledData("packages");
  if (!installed.empty()) return installed.string();
  return FromExecutable(PEREGRINE_PACKAGES_FROM_BUILD).string();
}

}  // namespace peregrine
