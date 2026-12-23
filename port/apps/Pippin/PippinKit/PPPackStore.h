// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * PPPackStore.h — the data packs Pippin can open: the one bundled with the
 * app and any installed under the store's root, and which one is active.
 *
 * Plain C++ (no Foundation), tested on the mac. Each installed pack is a
 * directory under the root holding `pack.json` and `pippin.ini`. The text
 * file `active` names the active pack's id and is replaced by rename; when it
 * is absent or names a pack that is not there, the bundled pack is active.
 */
#ifndef PIPPIN_PPPACKSTORE_H_
#define PIPPIN_PPPACKSTORE_H_

#include <functional>
#include <string>
#include <vector>

#include "fvkit/geo.h"

namespace pippin {

/** One pack the store can open. */
struct PackEntry {
  std::string id;    ///< `pack.json` id; "bundled" for a bundled pack without one
  std::string name;  ///< display name; the id when the manifest has none
  std::string dir;   ///< the pack directory
  bool bundled = false;
};

class PackStore {
 public:
  /** `root` holds installed packs and the `active` file; `bundled_dir` is the
   *  app's own pack. Neither has to exist. */
  PackStore(std::string root, std::string bundled_dir);

  const std::string& root() const { return root_; }

  /** The bundled pack. Its `dir` is empty when `bundled_dir` is not a pack. */
  PackEntry Bundled() const;

  /** Installed packs, by name then id. A directory without a readable
   *  `pack.json` or without `pippin.ini` is skipped, as is any directory
   *  whose name starts with '.' (an import or removal in progress). */
  std::vector<PackEntry> Installed() const;

  /** The pack named by `active`, else the bundled pack. */
  PackEntry Active() const;

  /**
   * Installs the `.pippinpack` zip at `zip_path` as `<root>/<id>`. The pack
   * may sit at the archive root or in one top-level folder. It is refused,
   * with the reason in the Status message, when it is not a zip, has no
   * manifest, has a manifest format this build does not read, shares the bundled pack's id, does
   * not fit in the free space, or fails `fv::pack::ValidatePack` (each failed
   * check is one line of `problems`). A pack with an installed id replaces
   * it; the active choice is unchanged. `progress` gets the fraction
   * extracted; returning false cancels with kInterrupted. Nothing is left
   * behind on failure.
   */
  fv::Status Import(const std::string& zip_path, PackEntry* out,
                    std::vector<std::string>* problems = nullptr,
                    const std::function<bool(double)>& progress = {});

  /** Deletes the installed pack `id`; when it was active the bundled pack
   *  becomes active. The bundled pack cannot be removed (kInvalidArg). The
   *  pack's user data under Documents is not touched. */
  fv::Status Remove(const std::string& id);

  /** Makes `id` active. The bundled pack's id clears the choice. kNotFound
   *  when no installed pack has that id; the previous choice then stands. */
  fv::Status SetActive(const std::string& id);

  /** Where a pack's user data lives under `documents`: `documents` itself for
   *  the bundled pack, so data from before packs stays where it was;
   *  `documents/Packs/<id>` for an installed one, the id made safe as a
   *  single path component. */
  static std::string DataDir(const PackEntry& pack, const std::string& documents);

 private:
  std::string root_;
  std::string bundled_dir_;
};

}  // namespace pippin

#endif  // PIPPIN_PPPACKSTORE_H_
