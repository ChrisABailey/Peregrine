// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_files.h — the pack's copied files: GL styles with their sprite
 * sheets, and pippin.ini written from a template.
 */
#ifndef FV_PACK_FILES_H_
#define FV_PACK_FILES_H_

#include <map>
#include <string>
#include <vector>

#include "fvkit/geo.h"

namespace fv {
namespace pack {

/** Copies `src` to `pack_dir/dst_rel`, creating directories. */
Status CopyIntoPack(const std::string& src, const std::string& pack_dir, const std::string& dst_rel);

/**
 * Copies a GL style to `pack_dir/dst_rel` (a file at the pack root) with the
 * sprite sheet its `sprite` names, placed at `symbols/<sheet name>` (and its
 * `@2x` pair when present). The style's bytes are kept when its `sprite`
 * already says `symbols/<sheet name>`; otherwise `sprite` is rewritten.
 * Pack-relative paths written are appended to `written`. kUnsupported for a
 * remote sprite, kNotFound for half a sheet.
 */
Status CopyStyle(const std::string& src, const std::string& pack_dir, const std::string& dst_rel,
                 std::vector<std::string>* written);

/**
 * Writes pippin.ini from `template_path`, keeping comments. `set` maps
 * dotted keys to the literal text after '='; each must exist in the
 * template (kInvalidArg names the missing ones). `drop` names whole sections
 * or dotted keys to leave out; a dropped key wins over `set`.
 */
Status WritePackIni(const std::string& template_path, const std::map<std::string, std::string>& set,
                    const std::vector<std::string>& drop, const std::string& dst);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_FILES_H_
