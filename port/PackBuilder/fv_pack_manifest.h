// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_manifest.h — a pack's `pack.json` (PB-D5), the validation every
 * builder and importer runs (PB-D11), and the `.pippinpack` zip.
 */
#ifndef FV_PACK_MANIFEST_H_
#define FV_PACK_MANIFEST_H_

#include <cstdint>
#include <string>
#include <vector>

#include "fv_pack_job.h"

namespace fv {
namespace pack {

constexpr const char* kManifestName = "pack.json";
constexpr const char* kIniName = "pippin.ini";
constexpr int kManifestFormat = 1;

struct ManifestFile {
  std::string path;  ///< pack-relative, '/'-separated
  uint64_t size = 0;
  std::string sha256;
};

struct PackManifest {
  int format = kManifestFormat;
  std::string id;
  std::string name;
  PackBounds bounds;
  std::string created;  ///< ISO 8601 UTC
  std::string builder;  ///< "fvpackbuild 1"
  bool elevation = false;  ///< the road graph carries heights
  std::vector<ManifestFile> files;
};

/** Parses pack.json text. */
Status ParseManifest(const std::string& json, PackManifest* out);
/** Reads `pack_dir/pack.json`. */
Status ReadManifest(const std::string& pack_dir, PackManifest* out);
/**
 * Lists and hashes every file under `pack_dir` except pack.json into
 * `manifest.files` (sorted by path), then writes `pack_dir/pack.json`.
 */
Status WriteManifest(const std::string& pack_dir, PackManifest* manifest);

/** The pippin.ini keys whose values are pack-relative file paths. */
const std::vector<std::string>& PackPathKeys();

struct ValidateOptions {
  bool check_hashes = true;  ///< re-hash every file against the manifest
};

/**
 * Checks a staged pack: the manifest parses and matches the files on disk
 * (no file missing, extra, resized or changed), pippin.ini reads, every path
 * key names a file in the pack, every listed layer file is a one-table
 * GeoPackage (`CheckPackLayers`), and every style's sprite sheet is complete.
 * Each failure is one line in `problems`; kInvalidArg when there are any.
 */
Status ValidatePack(const std::string& pack_dir, const ValidateOptions& options,
                    std::vector<std::string>* problems);

/**
 * Zips `pack_dir` to `zip_path` (deflate, entries at the archive root,
 * pack.json first). kUnsupported for a pack over 4 GiB, which needs zip64.
 */
Status WritePackZip(const std::string& pack_dir, const std::string& zip_path);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_MANIFEST_H_
