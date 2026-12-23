// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fvkit/hash/xxhash64.h — XXH64, the 64-bit non-cryptographic hash, written
 * from the published algorithm (Yann Collet's XXH64 specification). Used to
 * tell whether a large source file changed; not for security.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "fvkit/geo.h"

namespace fv {

/// Streaming XXH64. Feeding the input in any number of pieces gives the same
/// digest as hashing it in one call.
class XxHash64 {
 public:
  explicit XxHash64(uint64_t seed = 0);

  /// Restarts the hash with `seed`.
  void Reset(uint64_t seed = 0);
  /// Adds `size` bytes.
  void Update(const void* data, size_t size);
  /// The digest of everything added so far; Update may continue afterwards.
  uint64_t Digest() const;

  /// One-shot hash of a buffer.
  static uint64_t Hash(const void* data, size_t size, uint64_t seed = 0);

 private:
  uint64_t acc_[4];
  uint64_t seed_ = 0;
  uint64_t total_ = 0;
  unsigned char buf_[32];
  size_t buffered_ = 0;
};

/// Hashes the whole file at `path` (seed 0), reading it in large chunks.
/// kNotFound when it cannot be opened, kIoError on a read error.
Status XxHash64File(const std::string& path, uint64_t* out);

/// `h` as 16 lowercase hex digits, zero-padded.
std::string XxHash64Hex(uint64_t h);

}  // namespace fv
