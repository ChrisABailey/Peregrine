// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// DTED adapter implementation — see fvkit/formats/dted.h.

#include "fvkit/formats/dted.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <system_error>

#include "fv_dted_cell.h"
#include "fvkit/formats/frame_metadata.h"
#include "fvkit/formats/scan_interrupt.h"

namespace fs = std::filesystem;

namespace fv {

namespace {

// "<w|e>DDD" (case-insensitive) -> SW-corner longitude. w082 -> -82.
bool ParseLonDir(const std::string& name, int* sw_lon) {
  if (name.size() != 4) return false;
  char h = (char)std::tolower((unsigned char)name[0]);
  if (h != 'e' && h != 'w') return false;
  for (int i = 1; i < 4; ++i)
    if (!std::isdigit((unsigned char)name[i])) return false;
  int v = std::atoi(name.c_str() + 1);
  // SW corners run w180..e179; e180 would put the cell outside (-180, 180]
  if (v > 180 || (h == 'e' && v > 179)) return false;
  *sw_lon = (h == 'w') ? -v : v;
  return true;
}

// "<n|s>DD.dtL" (case-insensitive) -> SW-corner latitude + DTED level.
bool ParseCellFile(const std::string& name, int* sw_lat, int* level) {
  if (name.size() != 7) return false;
  char h = (char)std::tolower((unsigned char)name[0]);
  if (h != 'n' && h != 's') return false;
  if (!std::isdigit((unsigned char)name[1]) ||
      !std::isdigit((unsigned char)name[2]))
    return false;
  if (name[3] != '.' || std::tolower((unsigned char)name[4]) != 'd' ||
      std::tolower((unsigned char)name[5]) != 't')
    return false;
  if (name[6] < '0' || name[6] > '3') return false;
  int v = (name[1] - '0') * 10 + (name[2] - '0');
  if (v > 89) return false;
  *sw_lat = (h == 's') ? -v : v;
  *level = name[6] - '0';
  return true;
}

GeoRect CellBounds(int sw_lat, int sw_lon) {
  return GeoRect{{(double)sw_lat, (double)sw_lon},
                 {(double)sw_lat + 1.0, (double)sw_lon + 1.0}};
}

// Shared scan: one FrameInfo per cell file under root.
Status ScanTree(const std::string& root, std::vector<FrameInfo>* out) {
  std::error_code ec;
  fs::directory_iterator dirs(root, ec);
  if (ec)
    return Status::Error(kNotFound, "DTED root not readable: " + root + " (" +
                                        ec.message() + ")");
  for (const auto& d : dirs) {
    int sw_lon = 0;
    if (!d.is_directory(ec) || ec) continue;
    if (!ParseLonDir(d.path().filename().string(), &sw_lon)) continue;
    fs::directory_iterator files(d.path(), ec);
    if (ec) continue;
    for (const auto& f : files) {
      if (ScanInterrupted()) return Status::Error(kInterrupted, "scan cancelled");
      int sw_lat = 0, level = 0;
      if (!f.is_regular_file(ec) || ec) continue;
      if (!ParseCellFile(f.path().filename().string(), &sw_lat, &level))
        continue;
      FrameInfo info;
      info.path = f.path().string();
      info.bounds = CellBounds(sw_lat, sw_lon);
      info.series_key = "DTED" + std::string(1, (char)('0' + level));
      info.size_bytes = (int64_t)f.file_size(ec);
      if (ec) info.size_bytes = 0;
      out->push_back(std::move(info));
    }
  }
  std::sort(out->begin(), out->end(),
            [](const FrameInfo& a, const FrameInfo& b) { return a.path < b.path; });
  return Status::Ok();
}

}  // namespace

// ---------------------------------------------------------------------------
// DtedFrameEnumerator
// ---------------------------------------------------------------------------

Status DtedFrameEnumerator::Begin(const std::string& dir) {
  frames_.clear();
  next_ = 0;
  return ScanTree(dir, &frames_);
}

bool DtedFrameEnumerator::Next(FrameInfo* info) {
  if (next_ >= frames_.size()) return false;
  *info = frames_[next_++];
  return true;
}

// ---------------------------------------------------------------------------
// DtedElevationSource
// ---------------------------------------------------------------------------

DtedElevationSource::DtedElevationSource(const std::string& root_dir) {
  std::vector<FrameInfo> frames;
  scan_status_ = ScanTree(root_dir, &frames);
  if (!scan_status_.ok()) return;
  for (const FrameInfo& f : frames) {
    int sw_lat = (int)std::lround(f.bounds.ll.lat);
    int sw_lon = (int)std::lround(f.bounds.ll.lon);
    int level = f.series_key.back() - '0';
    cells_[{sw_lat, sw_lon}].push_back(CellRef{level, f.path});
    if (!has_cells_) {
      bounds_ = f.bounds;
      has_cells_ = true;
    } else {
      bounds_.ll.lat = std::min(bounds_.ll.lat, f.bounds.ll.lat);
      bounds_.ll.lon = std::min(bounds_.ll.lon, f.bounds.ll.lon);
      bounds_.ur.lat = std::max(bounds_.ur.lat, f.bounds.ur.lat);
      bounds_.ur.lon = std::max(bounds_.ur.lon, f.bounds.ur.lon);
    }
  }
  for (auto& kv : cells_)  // highest level (finest posts) first
    std::sort(kv.second.begin(), kv.second.end(),
              [](const CellRef& a, const CellRef& b) { return a.level > b.level; });
}

DtedElevationSource::~DtedElevationSource() = default;

GeoRect DtedElevationSource::Bounds() const { return bounds_; }

DtedCell* DtedElevationSource::CellFor(const GeoPoint& p) {
  if (!scan_status_.ok()) return nullptr;

  CellKey key{(int)std::floor(p.lat), (int)std::floor(p.lon)};
  auto refs = cells_.find(key);
  if (refs == cells_.end()) return nullptr;

  auto opened = open_cells_.find(key);
  if (opened == open_cells_.end()) {
    auto cell = std::make_unique<DtedCell>();
    bool ok = false;
    for (const CellRef& ref : refs->second) {
      if (cell->Open(ref.path, (double)key.first, (double)key.second)) {
        ok = true;
        break;
      }
    }
    if (!ok) cell.reset();
    opened = open_cells_.emplace(key, std::move(cell)).first;
  }
  return opened->second.get();
}

Status DtedElevationSource::GetElevation(const GeoPoint& p,
                                         float* elevation_meters) {
  if (elevation_meters == nullptr)
    return Status::Error(kInvalidArg, "elevation_meters is null");
  if (!scan_status_.ok()) return scan_status_;

  CellKey key{(int)std::floor(p.lat), (int)std::floor(p.lon)};
  if (cells_.find(key) == cells_.end())
    return Status::Error(kOutOfCoverage, "no DTED cell covers the point");

  DtedCell* cell = CellFor(p);
  if (cell == nullptr)
    return Status::Error(kIoError, "cell file(s) exist but none opened: " +
                                       cells_.find(key)->second.front().path);

  long elev = 0;
  if (!cell->GetElevation(p.lat, p.lon, DTED_ELEVATION_METERS, elev))
    return Status::Error(kIoError, "elevation read failed in " +
                                       cells_.find(key)->second.front().path);
  if (elev == PARTIAL_DTED_ELEVATION)  // void post -> NaN, Status ok (D4)
    *elevation_meters = std::numeric_limits<float>::quiet_NaN();
  else
    *elevation_meters = (float)elev;
  return Status::Ok();
}

bool DtedElevationSource::PostSpacing(const GeoPoint& p, double* lat_deg,
                                      double* lon_deg) {
  DtedCell* cell = CellFor(p);
  if (cell == nullptr) return false;
  const int ns = cell->NsPosts(), ew = cell->EwPosts();
  if (ns < 2 || ew < 2) return false;
  // A cell is one degree square, so the spacing is 1/(posts - 1) either way.
  // The east-west count is the smaller one at high latitude -- that is the
  // DTED thinning FalconView reproduced with a hard-coded zone table
  // (contour.cpp's DTED_Zone_Conversion); the file says it itself.
  if (lat_deg != nullptr) *lat_deg = 1.0 / (ns - 1);
  if (lon_deg != nullptr) *lon_deg = 1.0 / (ew - 1);
  return true;
}

// MARK: Header metadata

namespace {

constexpr size_t kUhlLen = 80, kDsiLen = 648, kAccLen = 2700;

/// `len` bytes of `rec` from `off`, trailing and leading blanks removed.
std::string Field(const std::string& rec, size_t off, size_t len) {
  if (off >= rec.size()) return std::string();
  std::string v = rec.substr(off, std::min(len, rec.size() - off));
  const size_t b = v.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return std::string();
  return v.substr(b, v.find_last_not_of(" \t\r\n") - b + 1);
}

/// "0820000W" (DDDMMSSH) as 82°00'00" W; anything else verbatim.
std::string DmsField(const std::string& v) {
  if (v.size() != 8 && v.size() != 7) return v;
  const size_t d = v.size() - 5;  // DDD or DD
  for (size_t i = 0; i + 1 < v.size(); ++i)
    if (!std::isdigit((unsigned char)v[i])) return v;
  return std::to_string(std::atoi(v.substr(0, d).c_str())) + "\xC2\xB0" + v.substr(d, 2) + "'" +
         v.substr(d + 2, 2) + "\" " + v.back();
}

/// Tenths of an arc second ("0030") as 3.0".
std::string IntervalField(const std::string& v) {
  if (v.empty() || v.find_first_not_of("0123456789") != std::string::npos) return v;
  const int t = std::atoi(v.c_str());
  return std::to_string(t / 10) + "." + std::to_string(t % 10) + "\"";
}

/// A YYMM date as YYYY-MM; DTED predates 2000, so a year from 60 up is 19YY.
std::string YymmField(const std::string& v) {
  if (v.size() != 4 || v.find_first_not_of("0123456789") != std::string::npos) return v;
  if (v == "0000") return std::string();
  const int yy = std::atoi(v.substr(0, 2).c_str());
  return std::to_string(yy >= 60 ? 1900 + yy : 2000 + yy) + "-" + v.substr(2, 2);
}

/// Accuracy in meters, or "NA" when the producer gave none.
std::string MetersField(const std::string& v) {
  if (v.empty() || v == "NA") return v;
  if (v.find_first_not_of("0123456789") != std::string::npos) return v;
  return std::to_string(std::atoi(v.c_str())) + " m";
}

/// A one-letter classification code with its name.
std::string SecurityField(const std::string& v) {
  if (v.empty()) return v;
  const char c = (char)std::toupper((unsigned char)v[0]);
  const char* name = c == 'U' ? "Unclassified" : c == 'C' ? "Confidential"
                   : c == 'S' ? "Secret" : c == 'R' ? "Restricted" : nullptr;
  return name ? std::string(name) + " (" + v + ")" : v;
}

}  // namespace

Status DescribeDtedFrame(const std::string& path, std::vector<FrameMetadataRow>* out) {
  if (out == nullptr) return Status::Error(kInvalidArg, "out is null");
  out->clear();
  std::ifstream in(path, std::ios::binary);
  if (!in) return Status::Error(kIoError, "cannot open " + path);
  // A tape-style file puts VOL/HDR records ahead of the UHL.
  std::string head(4096, '\0');
  in.read(&head[0], (std::streamsize)head.size());
  head.resize((size_t)in.gcount());
  const size_t uhl_at = head.find("UHL1");
  if (uhl_at == std::string::npos || uhl_at % kUhlLen != 0)
    return Status::Error(kUnsupported, "no DTED UHL record in " + path);
  std::string recs(kUhlLen + kDsiLen + kAccLen, ' ');
  in.clear();
  in.seekg((std::streamoff)uhl_at);
  in.read(&recs[0], (std::streamsize)recs.size());
  recs.resize((size_t)in.gcount());
  if (recs.size() < kUhlLen) return Status::Error(kIoError, "short UHL record in " + path);

  auto add = [out](const char* key, std::string value) {
    if (!value.empty()) out->push_back(FrameMetadataRow{key, std::move(value)});
  };
  const std::string uhl = recs.substr(0, kUhlLen);
  add("Origin longitude", DmsField(Field(uhl, 4, 8)));
  add("Origin latitude", DmsField(Field(uhl, 12, 8)));
  add("Longitude interval", IntervalField(Field(uhl, 20, 4)));
  add("Latitude interval", IntervalField(Field(uhl, 24, 4)));
  add("Vertical accuracy (UHL)", MetersField(Field(uhl, 28, 4)));
  add("Security (UHL)", SecurityField(Field(uhl, 32, 3)));
  add("Unique reference (UHL)", Field(uhl, 35, 12));
  add("Longitude lines", Field(uhl, 47, 4));
  add("Latitude points", Field(uhl, 51, 4));

  if (recs.size() >= kUhlLen + kDsiLen && recs.compare(kUhlLen, 3, "DSI") == 0) {
    const std::string dsi = recs.substr(kUhlLen, kDsiLen);
    add("Security (DSI)", SecurityField(Field(dsi, 3, 1)));
    add("Release marking", Field(dsi, 4, 2));
    add("Handling", Field(dsi, 6, 27));
    add("Series", Field(dsi, 59, 5));
    add("Unique reference (DSI)", Field(dsi, 64, 15));
    add("Edition", Field(dsi, 87, 2));
    add("Match/merge version", Field(dsi, 89, 1));
    add("Maintenance date", YymmField(Field(dsi, 90, 4)));
    add("Match/merge date", YymmField(Field(dsi, 94, 4)));
    add("Producer", Field(dsi, 102, 8));
    std::string spec = Field(dsi, 126, 9);
    const std::string change = Field(dsi, 135, 2);
    if (!spec.empty() && !change.empty()) spec += " change " + change;
    add("Product specification", spec);
    add("Specification date", YymmField(Field(dsi, 137, 4)));
    add("Vertical datum", Field(dsi, 141, 3));
    add("Horizontal datum", Field(dsi, 144, 5));
    add("Collection system", Field(dsi, 149, 10));
    add("Compilation date", YymmField(Field(dsi, 159, 4)));
  }
  const size_t acc_at = kUhlLen + kDsiLen;
  if (recs.size() >= acc_at + 19 && recs.compare(acc_at, 3, "ACC") == 0) {
    add("Absolute horizontal accuracy", MetersField(Field(recs, acc_at + 3, 4)));
    add("Absolute vertical accuracy", MetersField(Field(recs, acc_at + 7, 4)));
    add("Relative horizontal accuracy", MetersField(Field(recs, acc_at + 11, 4)));
    add("Relative vertical accuracy", MetersField(Field(recs, acc_at + 15, 4)));
  }
  return Status::Ok();
}

}  // namespace fv
