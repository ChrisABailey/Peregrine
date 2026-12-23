// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/** fv_pack_sha256.h — SHA-256 (FIPS 180-4) for pack manifests. */
#ifndef FV_PACK_SHA256_H_
#define FV_PACK_SHA256_H_

#include <cstddef>
#include <cstdint>
#include <string>

#include "fvkit/geo.h"

namespace fv {
namespace pack {

/** Incremental SHA-256. */
class Sha256 {
 public:
  Sha256();
  void Update(const void* data, size_t size);
  /** Lower-case hex digest; the object is spent afterwards. */
  std::string HexDigest();

 private:
  void Block(const uint8_t* p);
  uint32_t h_[8];
  uint8_t buf_[64];
  size_t used_ = 0;
  uint64_t total_ = 0;
};

/** Hex digest of a string. */
std::string Sha256Hex(const std::string& data);
/** Hex digest of a file's bytes. kIoError when it cannot be read. */
Status Sha256File(const std::string& path, std::string* hex);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_SHA256_H_
