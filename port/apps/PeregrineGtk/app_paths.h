// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// app_paths.h — where the app finds what ships with it, relative to its own
/// executable: installed under any prefix, or in the build tree.
#pragma once

#include <string>

namespace peregrine {

/// Points MSPCCS_DATA at the GEOTRANS datum tables installed beside the app
/// (`<prefix>/share/peregrine/geotrans`) when the environment does not set it.
/// A build-tree binary has no such directory and leaves it unset.
void UseInstalledData();

/// Points DeskKit at the build tree's Python bridge, which is not beside the
/// shared core there. An installed app keeps DeskKit's default.
void UseBuildTreePythonBridge();

/// The packages shipped with the app: `<prefix>/share/peregrine/packages`
/// when installed, `build/packages` in the tree, or "" when there are none.
std::string SystemPackagesDirectory();

}  // namespace peregrine
