// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/** PBF header bounds — see fv_osm_pbf_header.h. */

#include "fv_osm_pbf_header.h"

#include <zlib.h>

#include <algorithm>
#include <fstream>
#include <limits>
#include <protozero/pbf_reader.hpp>
#include <utility>
#include <vector>

#include "fv_osm_reader.h"
#include "fvkit/formats/scan_interrupt.h"

namespace fv {

namespace {

// Field numbers from OSM's fileformat.proto and osmformat.proto.
enum : protozero::pbf_tag_type {
  kBlobHeaderType = 1,
  kBlobHeaderDataSize = 3,
  kBlobRaw = 1,
  kBlobRawSize = 2,
  kBlobZlibData = 3,
  kHeaderBlockBbox = 1,
  kBboxLeft = 1,
  kBboxRight = 2,
  kBboxTop = 3,
  kBboxBottom = 4,
};

constexpr double kNano = 1e-9;

/// Accumulates the bounds of every node; skips ways and relations.
class NodeBoundsSink : public routing::OsmSink {
 public:
  bool WantWays() const override { return false; }
  // A cancelled catalog scan stops the read; the caller sees the interrupt.
  bool Continue() const override { return !ScanInterrupted(); }
  void Node(int64_t, double lat, double lon) override {
    min_lat_ = std::min(min_lat_, lat);
    max_lat_ = std::max(max_lat_, lat);
    min_lon_ = std::min(min_lon_, lon);
    max_lon_ = std::max(max_lon_, lon);
    any_ = true;
  }
  void Way(const routing::OsmWay&) override {}

  bool any() const { return any_; }
  GeoRect bounds() const { return GeoRect{{min_lat_, min_lon_}, {max_lat_, max_lon_}}; }

 private:
  bool any_ = false;
  double min_lat_ = std::numeric_limits<double>::max();
  double max_lat_ = std::numeric_limits<double>::lowest();
  double min_lon_ = std::numeric_limits<double>::max();
  double max_lon_ = std::numeric_limits<double>::lowest();
};

/// Counts nodes by latitude and by longitude in 0.001 degree bins.
class NodeHistogramSink : public routing::OsmSink {
 public:
  bool WantWays() const override { return false; }
  bool Continue() const override { return !ScanInterrupted(); }
  void Node(int64_t, double lat, double lon) override {
    ++lat_[Bin(lat + 90.0, lat_.size())];
    ++lon_[Bin(lon + 180.0, lon_.size())];
    ++count_;
  }
  void Way(const routing::OsmWay&) override {}

  int64_t count() const { return count_; }
  /// The box left after dropping `fraction` of the nodes on each side.
  GeoRect Trimmed(double fraction) const {
    const int64_t drop = static_cast<int64_t>(static_cast<double>(count_) * fraction);
    const auto lat = Range(lat_, drop);
    const auto lon = Range(lon_, drop);
    return GeoRect{{lat.first - 90.0, lon.first - 180.0}, {lat.second - 90.0, lon.second - 180.0}};
  }

 private:
  static constexpr int kBinsPerDegree = 1000;
  static size_t Bin(double degrees, size_t bins) {
    const double b = std::max(0.0, degrees * kBinsPerDegree);
    return std::min(bins - 1, static_cast<size_t>(b));
  }
  static std::pair<double, double> Range(const std::vector<int64_t>& bins, int64_t drop) {
    size_t lo = 0, hi = bins.size() - 1;
    for (int64_t n = bins[lo]; n <= drop && lo < hi; n += bins[lo]) ++lo;
    for (int64_t n = bins[hi]; n <= drop && hi > lo; n += bins[hi]) --hi;
    return {double(lo) / kBinsPerDegree, double(hi + 1) / kBinsPerDegree};
  }

  std::vector<int64_t> lat_ = std::vector<int64_t>(180 * kBinsPerDegree, 0);
  std::vector<int64_t> lon_ = std::vector<int64_t>(360 * kBinsPerDegree, 0);
  int64_t count_ = 0;
};

/// Share of the nodes PbfDataBounds drops on each side.
constexpr double kStrayFraction = 0.001;

}  // namespace

Status ReadPbfHeaderBounds(const std::string& path, GeoRect* bounds, bool* has_bbox) {
  if (bounds == nullptr || has_bbox == nullptr)
    return Status::Error(kInvalidArg, "null output");
  *has_bbox = false;
  std::ifstream in(path.c_str(), std::ios::binary);
  if (!in) return Status::Error(kNotFound, "cannot open " + path);

  unsigned char len_be[4];
  if (!in.read(reinterpret_cast<char*>(len_be), 4))
    return Status::Error(kIoError, path + ": not an OSM PBF (empty)");
  const uint32_t header_len = (static_cast<uint32_t>(len_be[0]) << 24) |
                              (static_cast<uint32_t>(len_be[1]) << 16) |
                              (static_cast<uint32_t>(len_be[2]) << 8) | len_be[3];
  if (header_len == 0 || header_len > (64u << 10))
    return Status::Error(kIoError, path + ": not an OSM PBF (blob header length)");
  std::string header(header_len, '\0');
  if (!in.read(&header[0], header_len))
    return Status::Error(kIoError, path + ": truncated blob header");

  std::string type;
  uint32_t data_size = 0;
  try {
    protozero::pbf_reader hdr(header.data(), header.size());
    while (hdr.next()) {
      switch (hdr.tag()) {
        case kBlobHeaderType: type = hdr.get_string(); break;
        case kBlobHeaderDataSize: data_size = static_cast<uint32_t>(hdr.get_int32()); break;
        default: hdr.skip(); break;
      }
    }
  } catch (const std::exception&) {
    return Status::Error(kIoError, path + ": not an OSM PBF (blob header)");
  }
  if (type != "OSMHeader")
    return Status::Error(kIoError, path + ": first blob is not OSMHeader");
  if (data_size > (32u << 20))
    return Status::Error(kIoError, path + ": implausible header blob size");
  std::string blob(data_size, '\0');
  if (!in.read(&blob[0], data_size)) return Status::Error(kIoError, path + ": truncated header blob");

  std::string block;
  try {
    protozero::pbf_reader b(blob.data(), blob.size());
    protozero::data_view zlib_data;
    uint32_t raw_size = 0;
    bool have_raw = false, have_zlib = false;
    while (b.next()) {
      switch (b.tag()) {
        case kBlobRaw: {
          const protozero::data_view raw = b.get_view();
          block.assign(raw.data(), raw.size());
          have_raw = true;
          break;
        }
        case kBlobRawSize: raw_size = static_cast<uint32_t>(b.get_int32()); break;
        case kBlobZlibData:
          zlib_data = b.get_view();
          have_zlib = true;
          break;
        default: b.skip(); break;
      }
    }
    if (!have_raw) {
      if (!have_zlib) return Status::Error(kUnsupported, path + ": header blob is neither raw nor zlib");
      if (raw_size > (32u << 20)) return Status::Error(kIoError, path + ": implausible header size");
      block.resize(raw_size);
      uLongf out_len = raw_size;
      const int rc = uncompress(reinterpret_cast<Bytef*>(&block[0]), &out_len,
                                reinterpret_cast<const Bytef*>(zlib_data.data()),
                                static_cast<uLong>(zlib_data.size()));
      if (rc != Z_OK || out_len != raw_size)
        return Status::Error(kIoError, path + ": header inflate failed");
    }

    protozero::pbf_reader hb(block.data(), block.size());
    while (hb.next()) {
      if (hb.tag() != kHeaderBlockBbox) {
        hb.skip();
        continue;
      }
      int64_t left = 0, right = 0, top = 0, bottom = 0;
      protozero::pbf_reader bb = hb.get_message();
      while (bb.next()) {
        switch (bb.tag()) {
          case kBboxLeft: left = bb.get_sint64(); break;
          case kBboxRight: right = bb.get_sint64(); break;
          case kBboxTop: top = bb.get_sint64(); break;
          case kBboxBottom: bottom = bb.get_sint64(); break;
          default: bb.skip(); break;
        }
      }
      *bounds = GeoRect{{bottom * kNano, left * kNano}, {top * kNano, right * kNano}};
      *has_bbox = true;
    }
  } catch (const std::exception&) {
    return Status::Error(kIoError, path + ": malformed header block");
  }
  return Status::Ok();
}

Status PbfBounds(const std::string& path, GeoRect* bounds, PbfBoundsSource* source) {
  if (bounds == nullptr || source == nullptr) return Status::Error(kInvalidArg, "null output");
  bool has_bbox = false;
  Status s = ReadPbfHeaderBounds(path, bounds, &has_bbox);
  if (!s.ok()) return s;
  if (has_bbox) {
    *source = PbfBoundsSource::kHeader;
    return Status::Ok();
  }
  NodeBoundsSink sink;
  s = routing::ReadOsmFile(path, &sink);
  if (!s.ok()) return s;
  if (ScanInterrupted()) return Status::Error(kInterrupted, "scan cancelled");
  if (!sink.any()) return Status::Error(kNotFound, path + " holds no nodes");
  *bounds = sink.bounds();
  *source = PbfBoundsSource::kFullRead;
  return Status::Ok();
}

Status PbfDataBounds(const std::string& path, GeoRect* bounds, PbfBoundsSource* source) {
  if (bounds == nullptr || source == nullptr) return Status::Error(kInvalidArg, "null output");
  bool has_bbox = false;
  Status s = ReadPbfHeaderBounds(path, bounds, &has_bbox);
  if (!s.ok()) return s;
  if (has_bbox) {
    *source = PbfBoundsSource::kHeader;
    return Status::Ok();
  }
  NodeHistogramSink sink;
  s = routing::ReadOsmFile(path, &sink);
  if (!s.ok()) return s;
  if (ScanInterrupted()) return Status::Error(kInterrupted, "scan cancelled");
  if (sink.count() == 0) return Status::Error(kNotFound, path + " holds no nodes");
  *bounds = sink.Trimmed(kStrayFraction);
  *source = PbfBoundsSource::kFullRead;
  return Status::Ok();
}

}  // namespace fv
