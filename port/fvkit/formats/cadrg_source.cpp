// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// CadrgRasterSource + CadrgFrameCache implementation — see fvkit/formats/
// cadrg.h. C++14 TU: includes the decoder (imgdisp.h, CString-based) and
// fv::CadrgFrame. Legacy types stay inside Impl.

#include "fvkit/formats/cadrg.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#include "fv_compat.h"       // BOOL/FALSE etc. for the decoder headers
#include "fv_cstring.h"      // CString (RPFRenderer signatures)
#include "fv_cadrg_frame.h"  // fv::CadrgFrame (port/CadrgMapServer)
#include "imgdisp.h"         // RPFRenderer (port/CadrgDecoder)
#include "cdb_base.h"        // nitf_rpf_file (NITF + RPF header parse)
#include "fvkit/formats/frame_metadata.h"

namespace fv {

namespace {
constexpr int kFrameSize = 1536;  // CADRG_FRAME_WIDTH_IN_PIX
}

struct CadrgRasterSource::Impl {
  std::string path;
  CadrgFrameProperties props;
  bool is_open = false;
  bool decoded = false;
  std::vector<unsigned char> rgba;  // kFrameSize^2 * 4, lazily filled

  // Decode the whole frame once (the decoder always expands all 1536^2).
  Status Decode() {
    if (decoded) return Status::Ok();
    std::vector<unsigned char> rgb((size_t)kFrameSize * kFrameSize * 3);
    RPFRenderer renderer;
    int rc = renderer.get_rgb_image(path.c_str(), FALSE /*CADRG, not CIB*/, 0,
                                    0, kFrameSize, kFrameSize, rgb.data());
    if (rc != 0)
      return Status::Error(kIoError,
                           "CADRG decode failed (" + std::to_string(rc) +
                               "): " + path);
    rgba.resize((size_t)kFrameSize * kFrameSize * 4);
    for (size_t i = 0, n = (size_t)kFrameSize * kFrameSize; i < n; ++i) {
      rgba[4 * i + 0] = rgb[3 * i + 0];
      rgba[4 * i + 1] = rgb[3 * i + 1];
      rgba[4 * i + 2] = rgb[3 * i + 2];
      rgba[4 * i + 3] = 255;
    }
    decoded = true;
    return Status::Ok();
  }
};

CadrgRasterSource::CadrgRasterSource() : impl_(new Impl) {}
CadrgRasterSource::~CadrgRasterSource() = default;

Status CadrgRasterSource::Open(const std::string& path) {
  if (impl_->is_open) return Status::Error(kInvalidArg, "already open");
  fv::CadrgFrame frame;
  if (!frame.GetFrameProperties(path, &impl_->props) || !impl_->props.supported)
    return Status::Error(kUnsupported, "not a recognized CADRG frame: " + path);
  impl_->path = path;
  impl_->is_open = true;
  return Status::Ok();
}

GeoRect CadrgRasterSource::Bounds() const {
  if (!impl_->is_open) return GeoRect{};
  const auto& p = impl_->props;
  return GeoRect{{p.ll_lat, p.ll_lon}, {p.ur_lat, p.ur_lon}};
}

Status CadrgRasterSource::Info(ImageInfo* info) const {
  if (info == nullptr) return Status::Error(kInvalidArg, "info is null");
  if (!impl_->is_open) return Status::Error(kInvalidArg, "not open");
  info->size = PixelSize{kFrameSize, kFrameSize};
  info->bounds = Bounds();
  return Status::Ok();
}

Status CadrgRasterSource::ReadBlock(const PixelRect& r, PixelBuffer* out) {
  if (out == nullptr) return Status::Error(kInvalidArg, "out is null");
  if (!impl_->is_open) return Status::Error(kInvalidArg, "not open");
  if (r.width <= 0 || r.height <= 0 || r.x < 0 || r.y < 0 ||
      r.x + r.width > kFrameSize || r.y + r.height > kFrameSize)
    return Status::Error(kInvalidArg, "block rect outside frame");

  Status s = impl_->Decode();
  if (!s.ok()) return s;

  *out = PixelBuffer(r.width, r.height);
  for (int y = 0; y < r.height; ++y) {
    const unsigned char* src =
        impl_->rgba.data() + ((size_t)(r.y + y) * kFrameSize + r.x) * 4;
    std::memcpy(out->Row(y), src, (size_t)r.width * 4);
  }
  return Status::Ok();
}

// Equal-arc frames: pixel (0,0) is the NW corner; lon increases east with
// column, lat decreases south with row. Polar frames are non-linear -> not
// supported here (none in CONUS/TestData).
Status CadrgRasterSource::PixelToGeo(double px, double py, GeoPoint* p) const {
  if (p == nullptr) return Status::Error(kInvalidArg, "p is null");
  if (!impl_->is_open) return Status::Error(kInvalidArg, "not open");
  const auto& pr = impl_->props;
  if (pr.is_polar)
    return Status::Error(kUnsupported, "polar CADRG transform not implemented");
  p->lon = pr.ll_lon + px * pr.deg_per_pixel_lon;
  p->lat = pr.ur_lat - py * pr.deg_per_pixel_lat;
  return Status::Ok();
}

Status CadrgRasterSource::GeoToPixel(const GeoPoint& p, double* px,
                                     double* py) const {
  if (px == nullptr || py == nullptr)
    return Status::Error(kInvalidArg, "px/py is null");
  if (!impl_->is_open) return Status::Error(kInvalidArg, "not open");
  const auto& pr = impl_->props;
  if (pr.is_polar)
    return Status::Error(kUnsupported, "polar CADRG transform not implemented");
  *px = (p.lon - pr.ll_lon) / pr.deg_per_pixel_lon;
  *py = (pr.ur_lat - p.lat) / pr.deg_per_pixel_lat;
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// CadrgFrameCache
// ---------------------------------------------------------------------------

CadrgFrameCache::CadrgFrameCache(size_t capacity)
    : capacity_(capacity == 0 ? 1 : capacity) {}
CadrgFrameCache::~CadrgFrameCache() = default;

std::shared_ptr<CadrgRasterSource> CadrgFrameCache::Get(const std::string& path,
                                                        Status* status) {
  Status ignored;
  Status& st = status ? *status : ignored;

  auto it = std::find_if(entries_.begin(), entries_.end(),
                         [&](const Entry& e) { return e.path == path; });
  if (it != entries_.end()) {
    Entry hit = std::move(*it);      // move to front (most-recently-used)
    entries_.erase(it);
    entries_.insert(entries_.begin(), std::move(hit));
    st = Status::Ok();
    return entries_.front().source;
  }

  auto source = std::make_shared<CadrgRasterSource>();
  st = source->Open(path);
  if (!st.ok()) return nullptr;

  entries_.insert(entries_.begin(), Entry{path, source});
  if (entries_.size() > capacity_) entries_.pop_back();  // evict LRU
  return source;
}

size_t CadrgFrameCache::Size() const { return entries_.size(); }

// ---------------------------------------------------------------------------
// Header metadata
// ---------------------------------------------------------------------------

namespace {

/// Leading and trailing blanks removed.
std::string Trim(const std::string& v) {
  const size_t b = v.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return std::string();
  return v.substr(b, v.find_last_not_of(" \t\r\n") - b + 1);
}

/// "1:5,000,000".
std::string ScaleText(double denom) {
  std::string digits = std::to_string((long long)(denom + 0.5));
  for (int i = (int)digits.size() - 3; i > 0; i -= 3) digits.insert((size_t)i, ",");
  return "1:" + digits;
}

/// A one-letter classification code with its name.
std::string ClassificationText(const std::string& v) {
  if (v.empty()) return v;
  const char c = (char)std::toupper((unsigned char)v[0]);
  const char* name = c == 'U' ? "Unclassified" : c == 'C' ? "Confidential"
                   : c == 'S' ? "Secret" : c == 'R' ? "Restricted" : c == 'T' ? "Top Secret"
                   : nullptr;
  return name ? std::string(name) + " (" + v + ")" : v;
}

/// NITF image subheader date (IDATIM) of the first image. The file header
/// length HL sits at byte 354 in both NITF 2.0 and 2.1, 40 bytes later when
/// a 2.0 header carries a downgrade event (FSDWNG 999998).
std::string ImageDate(FILE* fp, bool downgrade_event) {
  char hl[7] = {0};
  if (std::fseek(fp, 354 + (downgrade_event ? 40 : 0), SEEK_SET) != 0) return std::string();
  if (std::fread(hl, 1, 6, fp) != 6) return std::string();
  const long header_len = std::strtol(hl, nullptr, 10);
  char im[27] = {0};
  if (header_len <= 0 || std::fseek(fp, header_len, SEEK_SET) != 0) return std::string();
  if (std::fread(im, 1, 26, fp) != 26 || std::strncmp(im, "IM", 2) != 0) return std::string();
  std::string date(im + 12, 14);
  // Some producers leave the field binary zero.
  for (char c : date)
    if (!std::isprint((unsigned char)c)) return std::string();
  return Trim(date);
}

}  // namespace

Status DescribeCadrgFrame(const std::string& path, std::vector<FrameMetadataRow>* out) {
  if (out == nullptr) return Status::Error(kInvalidArg, "out is null");
  out->clear();
  auto add = [out](const char* key, std::string value) {
    value = Trim(value);
    if (!value.empty()) out->push_back(FrameMetadataRow{key, std::move(value)});
  };

  CadrgFrameProperties props;
  fv::CadrgFrame frame;
  const bool named = frame.GetFrameProperties(path, &props) && props.supported;

  FILE* fp = std::fopen(path.c_str(), "rb");
  if (fp == nullptr) return Status::Error(kIoError, "cannot open " + path);
  nitf_rpf_file file;
  if (file.read_header(fp) != SUCCESS) {
    std::fclose(fp);
    return Status::Error(kUnsupported, "no NITF/RPF header in " + path);
  }
  const NTF_file_header* nitf = file.get_nitf_hdr();
  const RPF_header_section_excluding_endianness* rpf = file.get_hdr();
  const bool wrapped = std::strncmp(nitf->m_file_type_and_version, "NITF", 4) == 0;
  std::string image_date;
  if (wrapped) {
    add("NITF version", nitf->m_file_type_and_version);
    add("Producer", nitf->m_originating_station_id);
    add("File date", nitf->m_file_date_and_time);
    add("Title", nitf->m_file_title);
    image_date = ImageDate(fp, std::strcmp(nitf->m_file_security_downgrade, "999998") == 0);
  }
  std::fclose(fp);
  add("Image date", image_date);
  add("RPF file name", (const char*)rpf->m_file_name);
  add("Specification", (const char*)rpf->m_governing_specification_number);
  add("Specification date", (const char*)rpf->m_governing_specification_date);
  add("Security", ClassificationText(Trim((const char*)rpf->m_security_classification)));
  add("Security country", (const char*)rpf->m_security_country_international_code);
  add("Release marking", (const char*)rpf->m_security_release_marking);

  if (named) {
    std::string series = props.series_name;
    if (!props.series_code.empty())
      series += series.empty() ? props.series_code : " (" + props.series_code + ")";
    add("Data series", series);
    if (props.scale_denom > 0) add("Scale", ScaleText(props.scale_denom));
    const size_t slash = path.find_last_of("/\\");
    const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    if (name.size() == 12) {
      std::string zone(1, (char)std::toupper((unsigned char)name[11]));
      if (props.is_polar) zone += " (polar)";
      add("Zone", zone);
      // CADRG names are fffffvvp.ssz: frame, version (edition), producer code.
      if (std::tolower((unsigned char)name[9]) != 'i') {
        add("Edition", name.substr(5, 2));
        add("Producer code", name.substr(7, 1));
      }
    }
    if (props.frame_number >= 0) add("Frame number", std::to_string(props.frame_number));
  }
  CadrgFileCoverage cov;
  if (ReadCadrgFileCoverage(path, &cov) && cov.ns_resolution > 0) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.2f m x %.2f m", cov.ns_resolution, cov.ew_resolution);
    add("Resolution (N-S x E-W)", buf);
  }
  return Status::Ok();
}

}  // namespace fv
