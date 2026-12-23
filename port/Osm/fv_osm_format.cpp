// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/** OsmFrameEnumerator — see fv_osm_format.h. */

#include "fv_osm_format.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <memory>
#include <mutex>
#include <system_error>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "fv_mbtiles.h"
#include "fv_osm_pbf_header.h"
#include "fv_osm_provenance.h"
#include "fvkit/formats/registry.h"
#include "fvkit/formats/scan_interrupt.h"
#include "fvkit/hash/xxhash64.h"

namespace fs = std::filesystem;

namespace fv {

namespace {

constexpr char kPbfSuffix[] = ".osm.pbf";
constexpr size_t kPbfSuffixLen = sizeof(kPbfSuffix) - 1;

std::mutex g_cache_mu;
std::string g_cache_dir;
OsmTileProfileNames g_profile_names;  // guarded by g_cache_mu

std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return s;
}

bool IsMbtiles(const fs::path& p) {
  return Lower(p.extension().string()) == ".mbtiles";
}

bool IsPbf(const fs::path& p) {
  const std::string name = Lower(p.filename().string());
  return name.size() > kPbfSuffixLen &&
         name.compare(name.size() - kPbfSuffixLen, kPbfSuffixLen, kPbfSuffix) == 0;
}

/// "kiawah" for ".../kiawah.osm.pbf".
std::string PbfKey(const fs::path& p) {
  const std::string name = p.filename().string();
  return name.substr(0, name.size() - kPbfSuffixLen);
}

bool DirWritable(const fs::path& dir) {
#ifdef _WIN32
  return _waccess(dir.wstring().c_str(), 2) == 0;
#else
  return access(dir.string().c_str(), W_OK) == 0;
#endif
}

/// Both paths name the same file, allowing for symlinked prefixes
/// (/var and /private/var) and relative spellings.
bool SameFile(const std::string& a, const std::string& b) {
  if (a == b) return true;
  std::error_code ec1, ec2;
  const fs::path ca = fs::weakly_canonical(a, ec1);
  const fs::path cb = fs::weakly_canonical(b, ec2);
  return !ec1 && !ec2 && ca == cb;
}

/// A vector .mbtiles opened for the scan, with its provenance if it has any.
struct TileSet {
  FrameInfo frame;
  bool has_provenance = false;
  TileProvenance provenance;
  bool in_scan = true;     ///< false: found in the tile cache folder only
  bool consumed = false;   ///< folded into a pbf's row
};

/// One pbf found by the scan.
struct Pbf {
  std::string path;
  GeoRect bounds;
  int64_t size = 0;
  std::string hash;        ///< filled on first need
  TileSet* derived = nullptr;
};

enum class OpenResult { kVector, kRaster, kUnreadable };

/// Opens `path` and fills its catalog row as a hand-built pyramid.
OpenResult OpenTileSet(const std::string& path, TileSet* out) {
  // Coverage is derived from the tile index: an MBTiles `bounds` value
  // cannot be trusted (see fv_mbtiles.h).
  MbtilesFile f;
  if (!f.Open(path).ok()) return OpenResult::kUnreadable;
  const std::string& fmt = f.format();
  if (!fmt.empty() && fmt != "pbf" && fmt != "mvt") return OpenResult::kRaster;

  FrameInfo& info = out->frame;
  info.path = path;
  info.bounds = f.Bounds();
  info.series_key = fs::path(path).stem().string();
  if (info.series_key.empty()) info.series_key = "osm";
  info.edition = f.version();
  info.scale = 0.0;
  info.scale_units = 0;
  std::error_code ec;
  info.size_bytes = static_cast<int64_t>(fs::file_size(path, ec));
  if (ec) info.size_bytes = 0;
  if (!ReadTileProvenance(f, &out->provenance, &out->has_provenance).ok())
    out->has_provenance = false;
  return OpenResult::kVector;
}

/// False when `recorded` names a different profile or config than `expected`.
bool ProfileMatches(const TileProvenance& recorded, const OsmTileProfileNames& expected) {
  if (!expected.profile.empty() && recorded.profile != expected.profile) return false;
  const std::string config = recorded.config.empty() ? expected.default_config : recorded.config;
  return expected.config.empty() || config == expected.config;
}

}  // namespace

void SetOsmTileCacheDir(const std::string& dir) {
  std::lock_guard<std::mutex> lock(g_cache_mu);
  g_cache_dir = dir;
}

std::string OsmTileCacheDir() {
  std::lock_guard<std::mutex> lock(g_cache_mu);
  return g_cache_dir;
}

void SetOsmTileProfileNames(const OsmTileProfileNames& names) {
  std::lock_guard<std::mutex> lock(g_cache_mu);
  g_profile_names = names;
}

OsmTileProfileNames GetOsmTileProfileNames() {
  std::lock_guard<std::mutex> lock(g_cache_mu);
  return g_profile_names;
}

Status OsmFrameEnumerator::Begin(const std::string& dir) {
  frames_.clear();
  next_ = 0;
  skipped_raster_ = 0;
  skipped_unreadable_ = 0;
  pbf_header_bounds_ = 0;
  pbf_full_reads_ = 0;
  pbf_hashes_ = 0;

  std::error_code ec;
  if (!fs::exists(dir, ec) || ec)
    return Status::Error(kNotFound, "OSM dir not found: " + dir);

  std::vector<std::string> tile_files, pbf_files;
  if (fs::is_regular_file(dir, ec) && !ec) {
    if (IsMbtiles(fs::path(dir))) tile_files.push_back(dir);
    else if (IsPbf(fs::path(dir))) pbf_files.push_back(dir);
    else return Status::Error(kUnsupported, dir + " is not an .mbtiles or .osm.pbf file");
  } else {
    fs::recursive_directory_iterator it(
        dir, fs::directory_options::skip_permission_denied, ec),
        end;
    if (ec) return Status::Error(kIoError, "cannot walk " + dir);
    for (; it != end; it.increment(ec)) {
      if (ScanInterrupted()) return Status::Error(kInterrupted, "scan cancelled");
      if (ec) break;
      if (!it->is_regular_file(ec) || ec) continue;
      if (IsMbtiles(it->path())) tile_files.push_back(it->path().string());
      else if (IsPbf(it->path())) pbf_files.push_back(it->path().string());
    }
  }
  if (tile_files.empty() && pbf_files.empty())
    return Status::Error(kUnsupported, "no .mbtiles or .osm.pbf files under " + dir);

  // Every tile set that may be a pbf's derived form: the scanned ones, and
  // the cache folder's ones that carry provenance.
  std::vector<std::unique_ptr<TileSet>> sets;
  for (const std::string& path : tile_files) {
    if (ScanInterrupted()) return Status::Error(kInterrupted, "scan cancelled");
    auto t = std::make_unique<TileSet>();
    const OpenResult r = OpenTileSet(path, t.get());
    if (r == OpenResult::kUnreadable) ++skipped_unreadable_;
    else if (r == OpenResult::kRaster) ++skipped_raster_;
    else sets.push_back(std::move(t));
  }
  const std::string cache_dir = OsmTileCacheDir();
  const OsmTileProfileNames expected = GetOsmTileProfileNames();
  if (!pbf_files.empty() && !cache_dir.empty() && fs::is_directory(cache_dir, ec)) {
    for (fs::directory_iterator it(cache_dir, ec), end; !ec && it != end; it.increment(ec)) {
      if (!it->is_regular_file(ec) || ec || !IsMbtiles(it->path())) continue;
      const std::string path = it->path().string();
      const bool scanned = std::any_of(sets.begin(), sets.end(), [&](const auto& t) {
        return SameFile(t->frame.path, path);
      });
      if (scanned) continue;
      auto t = std::make_unique<TileSet>();
      if (OpenTileSet(path, t.get()) != OpenResult::kVector || !t->has_provenance) continue;
      t->in_scan = false;
      sets.push_back(std::move(t));
    }
  }

  std::vector<Pbf> pbfs;
  for (const std::string& path : pbf_files) {
    if (ScanInterrupted()) return Status::Error(kInterrupted, "scan cancelled");
    Pbf p;
    p.path = path;
    PbfBoundsSource from = PbfBoundsSource::kHeader;
    const Status s = PbfBounds(path, &p.bounds, &from);
    if (s.code == kInterrupted) return s;
    if (!s.ok() || !StatSourceFile(path, &p.size, nullptr).ok()) {
      ++skipped_unreadable_;
      continue;
    }
    ++(from == PbfBoundsSource::kHeader ? pbf_header_bounds_ : pbf_full_reads_);
    pbfs.push_back(std::move(p));
  }

  // A tile set recorded against this very path is matched first, so a pbf
  // still where it was claims its tiles before a renamed copy can.
  for (Pbf& p : pbfs) {
    for (auto& t : sets) {
      if (t->consumed || !t->has_provenance || !SameFile(t->provenance.source, p.path)) continue;
      p.derived = t.get();
      t->consumed = true;
      break;
    }
  }
  // A moved or renamed pbf: same size and hash. Hashed only when a size matches.
  for (Pbf& p : pbfs) {
    if (p.derived != nullptr) continue;
    for (auto& t : sets) {
      if (t->consumed || !t->has_provenance || t->provenance.source_size != p.size) continue;
      if (p.hash.empty()) {
        if (ScanInterrupted()) return Status::Error(kInterrupted, "scan cancelled");
        uint64_t h = 0;
        if (!XxHash64File(p.path, &h).ok()) break;
        p.hash = XxHash64Hex(h);
        ++pbf_hashes_;
      }
      if (t->provenance.source_hash != p.hash) continue;
      p.derived = t.get();
      t->consumed = true;
      break;
    }
  }

  for (Pbf& p : pbfs) {
    if (ScanInterrupted()) return Status::Error(kInterrupted, "scan cancelled");
    const fs::path pbf_path(p.path);
    const std::string key = PbfKey(pbf_path);
    FrameInfo info;
    info.series_key = key.empty() ? "osm" : key;
    info.bounds = p.bounds;
    info.size_bytes = p.size;
    info.source_path = p.path;
    info.scale = 0.0;
    info.scale_units = 0;
    if (p.derived != nullptr) {
      TileCheck check;
      const Status s = CheckTileStatus(p.path, p.derived->frame.path, &check, p.hash);
      if (check.hashed) ++pbf_hashes_;
      info.path = p.derived->frame.path;
      info.edition = p.derived->frame.edition;
      TileStatus status = s.ok() ? check.status : TileStatus::kStale;
      if (status == TileStatus::kCurrent && !ProfileMatches(check.recorded, expected))
        status = TileStatus::kStale;
      info.tile_status = TileStatusName(status);
    } else {
      // Where a build would write: beside the pbf unless that folder is
      // read-only or a hand-built file already has the name.
      const fs::path beside = pbf_path.parent_path() / (key + ".mbtiles");
      if (DirWritable(pbf_path.parent_path()) && !fs::exists(beside, ec))
        info.path = beside.string();
      else if (!cache_dir.empty())
        info.path = (fs::path(cache_dir) / (key + ".mbtiles")).string();
      info.tile_status = TileStatusName(TileStatus::kMissing);
    }
    frames_.push_back(std::move(info));
  }
  for (auto& t : sets)
    if (t->in_scan && !t->consumed) frames_.push_back(std::move(t->frame));

  if (frames_.empty())
    return Status::Error(kUnsupported,
                         "no readable vector .mbtiles or .osm.pbf under " + dir);

  std::sort(frames_.begin(), frames_.end(),
            [](const FrameInfo& a, const FrameInfo& b) {
              return a.path < b.path;
            });
  return Status::Ok();
}

bool OsmFrameEnumerator::Next(FrameInfo* info) {
  if (next_ >= frames_.size()) return false;
  *info = frames_[next_++];
  return true;
}

Status DescribeOsmFrame(const std::string& path, std::vector<FrameMetadataRow>* out) {
  if (out == nullptr) return Status::Error(kInvalidArg, "out is null");
  out->clear();
  MbtilesFile mb;
  Status s = mb.Open(path);
  if (!s.ok()) return s;
  auto add = [out](std::string key, const std::string* value) {
    if (value != nullptr && !value->empty()) out->push_back(FrameMetadataRow{std::move(key), *value});
  };
  static const char* const kKeys[][2] = {
      {"name", "Name"},           {"description", "Description"}, {"version", "Version"},
      {"attribution", "Attribution"}, {"format", "Format"},       {"type", "Type"},
      {"minzoom", "Min zoom"},    {"maxzoom", "Max zoom"},        {"bounds", "Bounds"},
      {"center", "Center"},       {"generator", "Generator"}};
  for (const auto& k : kKeys) add(k[1], mb.Metadata(k[0]));
  static const char* const kProvenance[][2] = {
      {"fv_source", "Source extract"},     {"fv_source_size", "Source size (bytes)"},
      {"fv_source_mtime", "Source modified (Unix time)"}, {"fv_source_hash", "Source hash"},
      {"fv_profile", "Tile profile"},      {"fv_config", "Tile config"}};
  for (const auto& k : kProvenance) add(k[1], mb.Metadata(k[0]));
  for (const std::string& key : mb.MetadataKeys()) {
    if (key.compare(0, 3, "fv_") != 0) continue;
    bool known = false;
    for (const auto& k : kProvenance) known = known || key == k[0];
    if (!known) add(key, mb.Metadata(key));
  }
  std::string layers;
  for (const MbtilesLayerInfo& l : mb.layers()) layers += (layers.empty() ? "" : ", ") + l.id;
  add("Vector layers", &layers);
  for (const std::string& w : mb.warnings()) add("Warning", &w);
  return Status::Ok();
}

void RegisterOsmFormat() {
  if (FindFormat("osm") != nullptr) return;  // idempotent
  FormatFactories osm;
  osm.format_key = "osm";
  osm.make_enumerator = [] { return std::make_shared<OsmFrameEnumerator>(); };
  osm.describe_frame = DescribeOsmFrame;
  RegisterFormat(osm);
}

}  // namespace fv
