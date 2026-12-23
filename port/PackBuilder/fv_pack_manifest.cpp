// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_manifest.h"

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include <nlohmann/json.hpp>
#include <zlib.h>

#include "fv_pack_layers.h"
#include "fv_pack_sha256.h"
#include "fvkit/settings.h"

namespace fs = std::filesystem;
using nlohmann::json;

namespace fv {
namespace pack {

namespace {

Status ReadText(const std::string& path, std::string* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return Status::Error(kNotFound, "cannot read " + path);
  std::stringstream ss;
  ss << in.rdbuf();
  *out = ss.str();
  return Status::Ok();
}

std::string NowUtc() {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
#ifdef _WIN32
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  char buf[32];
  std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
  return buf;
}

/** Every regular file under `dir` as sorted '/'-separated relative paths. */
std::vector<std::string> ListFiles(const std::string& dir) {
  std::vector<std::string> out;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::end(it);
       it.increment(ec)) {
    if (it->is_regular_file()) {
      out.push_back(fs::relative(it->path(), dir).generic_string());
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

}  // namespace

Status ParseManifest(const std::string& text, PackManifest* out) {
  json j = json::parse(text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) return Status::Error(kInvalidArg, "pack.json is not JSON");
  PackManifest m;
  m.format = j.value("format", 0);
  if (m.format != kManifestFormat) {
    return Status::Error(kUnsupported, "pack.json format " + std::to_string(m.format));
  }
  m.id = j.value("id", std::string());
  m.name = j.value("name", std::string());
  m.created = j.value("created", std::string());
  m.builder = j.value("builder", std::string());
  m.elevation = j.value("elevation", false);
  auto b = j.find("bounds");
  if (b == j.end() || !b->is_array() || b->size() != 4 || !(*b)[0].is_number()) {
    return Status::Error(kInvalidArg, "pack.json bounds want [west, south, east, north]");
  }
  m.bounds = PackBounds{(*b)[0].get<double>(), (*b)[1].get<double>(), (*b)[2].get<double>(),
                        (*b)[3].get<double>()};
  if (auto f = j.find("files"); f != j.end() && f->is_array()) {
    for (const auto& e : *f) {
      ManifestFile mf;
      mf.path = e.value("path", std::string());
      mf.size = e.value("size", uint64_t{0});
      mf.sha256 = e.value("sha256", std::string());
      m.files.push_back(std::move(mf));
    }
  }
  if (m.id.empty() || m.name.empty()) return Status::Error(kInvalidArg, "pack.json needs id and name");
  *out = std::move(m);
  return Status::Ok();
}

Status ReadManifest(const std::string& pack_dir, PackManifest* out) {
  std::string text;
  Status st = ReadText((fs::path(pack_dir) / kManifestName).string(), &text);
  if (!st.ok()) return st;
  return ParseManifest(text, out);
}

Status WriteManifest(const std::string& pack_dir, PackManifest* m) {
  if (m->created.empty()) m->created = NowUtc();
  m->files.clear();
  for (const auto& rel : ListFiles(pack_dir)) {
    if (rel == kManifestName) continue;
    ManifestFile f;
    f.path = rel;
    const std::string full = (fs::path(pack_dir) / rel).string();
    std::error_code ec;
    f.size = fs::file_size(full, ec);
    Status st = Sha256File(full, &f.sha256);
    if (!st.ok()) return st;
    m->files.push_back(std::move(f));
  }
  json j;
  j["format"] = m->format;
  j["id"] = m->id;
  j["name"] = m->name;
  j["bounds"] = {m->bounds.west, m->bounds.south, m->bounds.east, m->bounds.north};
  j["created"] = m->created;
  j["builder"] = m->builder;
  j["elevation"] = m->elevation;
  json files = json::array();
  for (const auto& f : m->files) {
    files.push_back({{"path", f.path}, {"size", f.size}, {"sha256", f.sha256}});
  }
  j["files"] = files;
  std::ofstream out((fs::path(pack_dir) / kManifestName).string(), std::ios::binary | std::ios::trunc);
  if (!out) return Status::Error(kIoError, "cannot write pack.json in " + pack_dir);
  out << j.dump(2) << "\n";
  return out ? Status::Ok() : Status::Error(kIoError, "write failed: pack.json");
}

const std::vector<std::string>& PackPathKeys() {
  static const std::vector<std::string> kKeys = {
      "pippin.mbtiles", "pippin.font",  "osm.style",            "osm.style_dark", "routing.graph",
      "routing.rules",  "points.seed", "movingmap.demo_track", "tides.file"};
  return kKeys;
}

Status ValidatePack(const std::string& pack_dir, const ValidateOptions& options,
                    std::vector<std::string>* problems) {
  std::vector<std::string> p;
  auto in_pack = [&](const std::string& rel) { return fs::is_regular_file(fs::path(pack_dir) / rel); };

  PackManifest m;
  Status st = ReadManifest(pack_dir, &m);
  if (!st.ok()) {
    p.push_back("pack.json: " + st.message);
  } else {
    if (!m.bounds.Valid()) p.push_back("pack.json: bounds are not a valid box");
    std::set<std::string> listed;
    for (const auto& f : m.files) {
      listed.insert(f.path);
      const fs::path full = fs::path(pack_dir) / f.path;
      std::error_code ec;
      if (!fs::is_regular_file(full)) {
        p.push_back("missing: " + f.path);
        continue;
      }
      if (fs::file_size(full, ec) != f.size) {
        p.push_back("size differs: " + f.path);
        continue;
      }
      if (options.check_hashes) {
        std::string hex;
        if (!Sha256File(full.string(), &hex).ok() || hex != f.sha256) {
          p.push_back("contents differ: " + f.path);
        }
      }
    }
    for (const auto& rel : ListFiles(pack_dir)) {
      if (rel != kManifestName && !listed.count(rel)) p.push_back("not in pack.json: " + rel);
    }
  }

  Settings ini;
  const std::string ini_path = (fs::path(pack_dir) / kIniName).string();
  if (!in_pack(kIniName)) {
    p.push_back("missing: pippin.ini");
  } else if (!(st = ini.Load(ini_path)).ok()) {
    p.push_back("pippin.ini: " + st.message);
  } else {
    for (const auto& key : PackPathKeys()) {
      if (!ini.Has(key)) continue;
      const std::string rel = ini.GetString(key, "");
      if (!rel.empty() && !in_pack(rel)) p.push_back(key + " names " + rel + ", not in the pack");
    }
    CheckPackLayers(pack_dir, ini, &p);
    for (const char* key : {"pippin.mbtiles", "routing.graph", "osm.style"}) {
      if (ini.GetString(key, "").empty()) p.push_back(std::string("pippin.ini has no ") + key);
    }
    for (const char* key : {"osm.style", "osm.style_dark"}) {
      const std::string rel = ini.GetString(key, "");
      if (rel.empty() || !in_pack(rel)) continue;
      std::string text;
      if (!ReadText((fs::path(pack_dir) / rel).string(), &text).ok()) continue;
      json style = json::parse(text, nullptr, false);
      if (style.is_discarded()) {
        p.push_back(rel + " is not JSON");
        continue;
      }
      const std::string sprite = style.is_object() ? style.value("sprite", std::string()) : "";
      if (sprite.empty()) continue;
      const fs::path base = (fs::path(rel).parent_path() / sprite).lexically_normal();
      for (const char* ext : {".png", ".json"}) {
        const std::string sheet = base.generic_string() + ext;
        if (!in_pack(sheet)) p.push_back("sprite " + sheet + " (named by " + rel + ") is not in the pack");
      }
    }
  }

  const bool ok = p.empty();
  if (problems) *problems = std::move(p);
  return ok ? Status::Ok() : Status::Error(kInvalidArg, "pack " + pack_dir + " is not valid");
}

namespace {

void Put16(std::string* s, uint32_t v) {
  s->push_back(char(v & 0xff));
  s->push_back(char((v >> 8) & 0xff));
}
void Put32(std::string* s, uint32_t v) {
  Put16(s, v & 0xffff);
  Put16(s, v >> 16);
}

struct CentralEntry {
  std::string name;
  uint32_t crc = 0, csize = 0, usize = 0, offset = 0;
};

constexpr uint32_t kDosTime = 0;              // 00:00:00
constexpr uint32_t kDosDate = (46u << 9) | (1u << 5) | 1u;  // 2026-01-01; times are not meaningful here

std::string LocalHeader(const CentralEntry& e) {
  std::string h;
  Put32(&h, 0x04034b50);
  Put16(&h, 20);
  Put16(&h, 0x0800);  // UTF-8 names
  Put16(&h, 8);
  Put16(&h, kDosTime);
  Put16(&h, kDosDate);
  Put32(&h, e.crc);
  Put32(&h, e.csize);
  Put32(&h, e.usize);
  Put16(&h, static_cast<uint32_t>(e.name.size()));
  Put16(&h, 0);
  h += e.name;
  return h;
}

}  // namespace

Status WritePackZip(const std::string& pack_dir, const std::string& zip_path) {
  std::vector<std::string> files = ListFiles(pack_dir);
  auto man = std::find(files.begin(), files.end(), kManifestName);
  if (man != files.end()) std::rotate(files.begin(), man, man + 1);

  std::fstream out(zip_path, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
  if (!out) return Status::Error(kIoError, "cannot write " + zip_path);
  std::vector<CentralEntry> central;
  std::vector<char> in_buf(1 << 16), out_buf(1 << 16);
  const uint64_t kLimit = 0xffffffffull;

  for (const auto& rel : files) {
    CentralEntry e;
    e.name = rel;
    const uint64_t offset = static_cast<uint64_t>(out.tellp());
    if (offset >= kLimit) return Status::Error(kUnsupported, "pack over 4 GiB needs zip64");
    e.offset = static_cast<uint32_t>(offset);
    out << LocalHeader(e);

    std::ifstream in((fs::path(pack_dir) / rel).string(), std::ios::binary);
    if (!in) return Status::Error(kIoError, "cannot read " + rel);
    z_stream z{};
    if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
      return Status::Error(kInternal, "deflateInit2 failed");
    }
    uLong crc = crc32(0, nullptr, 0);
    uint64_t usize = 0, csize = 0;
    int flush = Z_NO_FLUSH;
    do {
      in.read(in_buf.data(), static_cast<std::streamsize>(in_buf.size()));
      const auto n = static_cast<uInt>(in.gcount());
      usize += n;
      crc = crc32(crc, reinterpret_cast<const Bytef*>(in_buf.data()), n);
      flush = in.eof() || n == 0 ? Z_FINISH : Z_NO_FLUSH;
      z.next_in = reinterpret_cast<Bytef*>(in_buf.data());
      z.avail_in = n;
      do {
        z.next_out = reinterpret_cast<Bytef*>(out_buf.data());
        z.avail_out = static_cast<uInt>(out_buf.size());
        deflate(&z, flush);
        const size_t have = out_buf.size() - z.avail_out;
        out.write(out_buf.data(), static_cast<std::streamsize>(have));
        csize += have;
      } while (z.avail_out == 0);
    } while (flush != Z_FINISH);
    deflateEnd(&z);
    if (in.bad()) return Status::Error(kIoError, "read failed: " + rel);
    if (usize >= kLimit || csize >= kLimit) return Status::Error(kUnsupported, rel + " over 4 GiB needs zip64");
    e.crc = static_cast<uint32_t>(crc);
    e.usize = static_cast<uint32_t>(usize);
    e.csize = static_cast<uint32_t>(csize);

    const auto end = out.tellp();
    out.seekp(static_cast<std::streamoff>(e.offset));
    out << LocalHeader(e);
    out.seekp(end);
    central.push_back(std::move(e));
  }

  const uint64_t cd_offset = static_cast<uint64_t>(out.tellp());
  std::string cd;
  for (const auto& e : central) {
    Put32(&cd, 0x02014b50);
    Put16(&cd, 20);
    Put16(&cd, 20);
    Put16(&cd, 0x0800);
    Put16(&cd, 8);
    Put16(&cd, kDosTime);
    Put16(&cd, kDosDate);
    Put32(&cd, e.crc);
    Put32(&cd, e.csize);
    Put32(&cd, e.usize);
    Put16(&cd, static_cast<uint32_t>(e.name.size()));
    Put16(&cd, 0);
    Put16(&cd, 0);
    Put16(&cd, 0);
    Put16(&cd, 0);
    Put32(&cd, 0);
    Put32(&cd, e.offset);
    cd += e.name;
  }
  if (cd_offset + cd.size() >= kLimit || central.size() >= 0xffff) {
    return Status::Error(kUnsupported, "pack over 4 GiB or 65535 files needs zip64");
  }
  std::string eocd;
  Put32(&eocd, 0x06054b50);
  Put16(&eocd, 0);
  Put16(&eocd, 0);
  Put16(&eocd, static_cast<uint32_t>(central.size()));
  Put16(&eocd, static_cast<uint32_t>(central.size()));
  Put32(&eocd, static_cast<uint32_t>(cd.size()));
  Put32(&eocd, static_cast<uint32_t>(cd_offset));
  Put16(&eocd, 0);
  out << cd << eocd;
  out.flush();
  return out ? Status::Ok() : Status::Error(kIoError, "write failed: " + zip_path);
}

}  // namespace pack
}  // namespace fv
