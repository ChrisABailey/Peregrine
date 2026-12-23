// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_desk_pack_session.h — reads a built Pippin pack for a pack session.
///
/// A pack session shows a pack in Peregrine as Pippin would use it: its tiles
/// and style as the base map, its points as an overlay, its road graph and
/// rules for routing, and its home view. `Desk::OpenPack` applies one and
/// `Desk::ClosePack` puts the previous catalog, settings and view back.
#pragma once

#include <string>
#include <vector>

#include "fv_pack_job.h"
#include "fv_pack_manifest.h"
#include "fvkit/geo.h"

namespace fv {
namespace desk {

/// One of a pack's read-only feature layers (`layers.files`).
struct PackLayer {
  std::string path;     ///< absolute
  bool visible = true;  ///< false when `layers.hidden` lists it
};

/// A pack's directory and the absolute paths its pippin.ini names; a path
/// the pack does not carry is empty.
struct PackContents {
  std::string dir;  ///< the pack directory; for a .pippinpack, where it was extracted
  pack::PackManifest manifest;
  std::string mbtiles, style, style_dark, graph, rules, points;
  pack::PackBounds home;  ///< `pippin.home_bounds`, else the manifest's bounds
  /// The layers that passed validation, in `layers.files` order.
  std::vector<PackLayer> layers;
  /// Layers left out of the session and why, one line each.
  std::vector<std::string> problems;
};

/// Reads the pack at `path`: a pack folder, its pack.json, or a .pippinpack,
/// which is extracted under `scratch_dir`. The pack must pass `ValidatePack`
/// (hashes not checked) and name its tiles. A problem naming a listed layer
/// file drops that layer into `problems` instead of refusing the pack.
/// kInvalidArg names the first problems; kNotFound when `path` does not exist.
Status ReadPack(const std::string& path, const std::string& scratch_dir, PackContents* out);

/// A new empty directory under the system temporary directory for one session.
std::string MakePackScratchDir();

}  // namespace desk
}  // namespace fv
