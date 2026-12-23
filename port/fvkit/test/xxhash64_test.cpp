// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/** fv::XxHash64 against the published reference vectors. */

#include "fvkit/hash/xxhash64.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

namespace {

std::string HexOf(const std::string& s) {
  return fv::XxHash64Hex(fv::XxHash64::Hash(s.data(), s.size()));
}

/// A deterministic byte pattern long enough to cross several 32-byte stripes.
std::string Pattern(size_t n) {
  std::string s(n, '\0');
  uint32_t x = 2463534242u;
  for (size_t i = 0; i < n; ++i) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s[i] = static_cast<char>(x & 0xff);
  }
  return s;
}

}  // namespace

TEST(XxHash64, ReferenceVectors) {
  EXPECT_EQ(HexOf(""), "ef46db3751d8e999");
  EXPECT_EQ(HexOf("a"), "d24ec4f1a98c6e5b");
  EXPECT_EQ(HexOf("abc"), "44bc2cf5ad770999");
  // 39 bytes: one full stripe plus a tail of 8-, 4- and 1-byte steps.
  EXPECT_EQ(HexOf("Nobody inspects the spammish repetition"), "fbcea83c8a378bf1");
}

TEST(XxHash64, StreamingInOddPiecesEqualsOneShot) {
  const std::string data = Pattern(1000);
  const uint64_t whole = fv::XxHash64::Hash(data.data(), data.size());
  for (size_t piece : {1u, 3u, 7u, 31u, 32u, 33u, 97u}) {
    fv::XxHash64 h;
    for (size_t at = 0; at < data.size(); at += piece)
      h.Update(data.data() + at, std::min(piece, data.size() - at));
    EXPECT_EQ(h.Digest(), whole) << "piece " << piece;
  }
  // Digest does not end the stream.
  fv::XxHash64 h;
  h.Update(data.data(), 500);
  (void)h.Digest();
  h.Update(data.data() + 500, 500);
  EXPECT_EQ(h.Digest(), whole);
}

TEST(XxHash64, FileMatchesBuffer) {
  const std::string data = Pattern(5u << 20);  // past one 4 MiB read chunk
  const fs::path p = fs::temp_directory_path() / "fv_xxhash64_test.bin";
  {
    FILE* f = std::fopen(p.string().c_str(), "wb");
    ASSERT_NE(f, nullptr);
    std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
  }
  uint64_t h = 0;
  ASSERT_TRUE(fv::XxHash64File(p.string(), &h).ok());
  EXPECT_EQ(h, fv::XxHash64::Hash(data.data(), data.size()));
  fs::remove(p);
  EXPECT_EQ(fv::XxHash64File(p.string(), &h).code, fv::kNotFound);
}

TEST(XxHash64, HexIsSixteenLowercaseDigits) {
  EXPECT_EQ(fv::XxHash64Hex(0), "0000000000000000");
  EXPECT_EQ(fv::XxHash64Hex(0xABCDEFull), "0000000000abcdef");
}
