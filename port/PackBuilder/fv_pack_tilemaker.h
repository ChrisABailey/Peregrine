// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_tilemaker.h — builds a pack's vector tiles from an `.osm.pbf` or
 * `.osm` with tilemaker and the Peregrine profile, the invocation
 * port/tools/build_region.py uses. The result is cut into the pack like any
 * `.mbtiles` source (port/pack-builder-plan.md, PB9).
 */
#ifndef FV_PACK_TILEMAKER_H_
#define FV_PACK_TILEMAKER_H_

#include <functional>
#include <string>
#include <vector>

#include "fv_pack_job.h"

namespace fv {
namespace pack {

/** Environment variables naming the tilemaker binary and its resources directory. */
inline constexpr char kTilemakerEnv[] = "FV_TILEMAKER";
inline constexpr char kTilemakerDirEnv[] = "FV_TILEMAKER_DIR";

struct TilemakerRun {
  std::string binary;         ///< explicit path; "" = FV_TILEMAKER, then PATH
  std::string resources_dir;  ///< working directory; "" = FV_TILEMAKER_DIR, then the binary's directory
  std::string config;         ///< config-peregrine.json
  std::string process;        ///< process-peregrine.lua
  std::string scratch_dir;    ///< holds tilemaker's --store; created and left for the caller to remove
};

/**
 * The tilemaker to run: `explicit_path` when given, else $FV_TILEMAKER, else
 * `tilemaker` on PATH. kNotFound naming the option and the variable when none
 * is an executable file.
 */
Status FindTilemaker(const std::string& explicit_path, std::string* out);

/** The working directory for `binary`: `explicit_dir`, else $FV_TILEMAKER_DIR, else the binary's directory. */
std::string TilemakerResourcesDir(const std::string& explicit_dir, const std::string& binary);

/** tilemaker's arguments after the program name, paths made absolute. */
std::vector<std::string> TilemakerArgs(const std::string& osm, const std::string& out_mbtiles,
                                       const PackBounds& bounds, const TilemakerRun& run);

/**
 * Runs tilemaker on `osm` over `bounds`, writing `out_mbtiles`. `keep_going`
 * is polled while it runs; false kills it (kInterrupted). A non-zero exit is
 * kIoError carrying tilemaker's last output lines.
 */
Status RunTilemaker(const std::string& osm, const std::string& out_mbtiles, const PackBounds& bounds,
                    const TilemakerRun& run, const std::function<bool()>& keep_going);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_TILEMAKER_H_
