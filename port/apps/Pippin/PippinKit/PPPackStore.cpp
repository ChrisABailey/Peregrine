// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "PPPackStore.h"

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <tuple>
#include <utility>

#include "fv_pack_manifest.h"
#include "fv_zip_reader.h"

namespace fs = std::filesystem;

namespace pippin {

namespace {

constexpr char kActiveFile[] = "active";
constexpr char kBundledId[] = "bundled";

/// Reads `dir` as a pack; false when it has no readable manifest or no ini.
bool ReadEntry(const fs::path& dir, PackEntry* out) {
  std::error_code ec;
  if (!fs::is_regular_file(dir / fv::pack::kIniName, ec)) return false;
  fv::pack::PackManifest manifest;
  if (!fv::pack::ReadManifest(dir.string(), &manifest).ok() || manifest.id.empty())
    return false;
  out->id = manifest.id;
  out->name = manifest.name.empty() ? manifest.id : manifest.name;
  out->dir = dir.string();
  out->bundled = false;
  return true;
}

/// The id stored in `active`, trimmed; "" when there is none.
std::string ReadActiveId(const fs::path& root) {
  std::ifstream in(root / kActiveFile);
  if (!in) return {};
  std::string id;
  std::getline(in, id);
  while (!id.empty() && (id.back() == '\r' || id.back() == ' ')) id.pop_back();
  return id;
}

/// `id` made safe as one path component.
std::string SafeComponent(const std::string& id) {
  std::string safe;
  for (char c : id) {
    const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
    safe += keep ? c : '_';
  }
  if (safe.empty() || safe == "." || safe == "..") safe = "pack";
  return safe;
}

/// The folder an imported pack is installed under. A leading '.' would hide
/// it from Installed().
std::string InstallFolder(const std::string& id) {
  std::string name = SafeComponent(id);
  if (name[0] == '.') name[0] = '_';
  return name;
}

/// A name under `root` no other import or removal in this process or another
/// is using; starts with '.' so Installed() skips it.
fs::path ScratchDir(const fs::path& root, const char* what) {
  static std::atomic<int> n{0};
  return root / ("." + std::string(what) + "-" + std::to_string(::getpid()) + "-" +
                 std::to_string(n++));
}

/// Deletes scratch directories another process left behind when it was
/// killed mid-import or mid-removal.
void RemoveStaleScratch(const fs::path& root) {
  const std::string mine = "-" + std::to_string(::getpid()) + "-";
  std::error_code ec;
  std::vector<fs::path> stale;
  for (const auto& item : fs::directory_iterator(root, ec)) {
    const std::string name = item.path().filename().string();
    const bool scratch = name.rfind(".import-", 0) == 0 || name.rfind(".removing-", 0) == 0;
    if (scratch && name.find(mine) == std::string::npos) stale.push_back(item.path());
  }
  for (const auto& p : stale) fs::remove_all(p, ec);
}

/// Removes `dir` and everything under it on destruction unless released.
class ScratchGuard {
 public:
  explicit ScratchGuard(fs::path dir) : dir_(std::move(dir)) {}
  ~ScratchGuard() {
    std::error_code ec;
    if (!dir_.empty()) fs::remove_all(dir_, ec);
  }
  ScratchGuard(const ScratchGuard&) = delete;
  ScratchGuard& operator=(const ScratchGuard&) = delete;

 private:
  fs::path dir_;
};

/// The archive folder holding `pack.json`: "" at the root, else "<dir>/"
/// when every pack entry sits under one top-level folder. False when the
/// archive has no manifest in either place.
bool FindPackPrefix(const std::vector<fv::ZipEntry>& entries, std::string* prefix) {
  std::string nested;
  for (const auto& e : entries) {
    if (e.name == fv::pack::kManifestName) {
      *prefix = "";
      return true;
    }
    const auto slash = e.name.find('/');
    if (slash != std::string::npos && e.name.substr(slash + 1) == fv::pack::kManifestName &&
        e.name.compare(0, slash, "__MACOSX") != 0)
      nested = e.name.substr(0, slash + 1);
  }
  if (nested.empty()) return false;
  *prefix = nested;
  return true;
}

/// Deletes what Finder's Compress adds to an archive: `__MACOSX/` and
/// `.DS_Store` files. They would otherwise fail the manifest's file list.
void RemoveFinderLitter(const fs::path& dir) {
  std::error_code ec;
  fs::remove_all(dir / "__MACOSX", ec);
  std::vector<fs::path> litter;
  for (auto it = fs::recursive_directory_iterator(dir, ec);
       it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (ec) break;
    if (it->path().filename() == ".DS_Store") litter.push_back(it->path());
  }
  for (const auto& p : litter) fs::remove(p, ec);
}

fv::Status Refuse(fv::StatusCode code, const std::string& why) {
  return fv::Status::Error(code, why);
}

}  // namespace

PackStore::PackStore(std::string root, std::string bundled_dir)
    : root_(std::move(root)), bundled_dir_(std::move(bundled_dir)) {}

PackEntry PackStore::Bundled() const {
  PackEntry entry;
  entry.bundled = true;
  std::error_code ec;
  if (bundled_dir_.empty() || !fs::is_directory(bundled_dir_, ec)) {
    entry.id = entry.name = kBundledId;
    return entry;
  }
  entry.dir = bundled_dir_;
  // A pack staged by stage_data.py has no manifest; it is still the bundled pack.
  fv::pack::PackManifest manifest;
  if (fv::pack::ReadManifest(bundled_dir_, &manifest).ok() && !manifest.id.empty()) {
    entry.id = manifest.id;
    entry.name = manifest.name.empty() ? manifest.id : manifest.name;
  } else {
    entry.id = entry.name = kBundledId;
  }
  return entry;
}

std::vector<PackEntry> PackStore::Installed() const {
  std::vector<PackEntry> packs;
  std::error_code ec;
  if (root_.empty() || !fs::is_directory(root_, ec)) return packs;
  for (const auto& item : fs::directory_iterator(root_, ec)) {
    if (!item.is_directory(ec)) continue;
    if (item.path().filename().string().rfind('.', 0) == 0) continue;
    PackEntry entry;
    if (ReadEntry(item.path(), &entry)) packs.push_back(std::move(entry));
  }
  std::sort(packs.begin(), packs.end(), [](const PackEntry& a, const PackEntry& b) {
    return std::tie(a.name, a.id, a.dir) < std::tie(b.name, b.id, b.dir);
  });
  return packs;
}

PackEntry PackStore::Active() const {
  const std::string id = ReadActiveId(root_);
  if (!id.empty()) {
    for (auto& pack : Installed())
      if (pack.id == id) return pack;
  }
  return Bundled();
}

fv::Status PackStore::SetActive(const std::string& id) {
  std::error_code ec;
  const fs::path active = fs::path(root_) / kActiveFile;
  if (id == Bundled().id) {
    fs::remove(active, ec);
    return ec ? fv::Status::Error(fv::kIoError, "Could not clear the active pack: " + ec.message())
              : fv::Status::Ok();
  }
  const auto packs = Installed();
  if (std::none_of(packs.begin(), packs.end(), [&](const PackEntry& p) { return p.id == id; }))
    return fv::Status::Error(fv::kNotFound, "No installed pack has the id \"" + id + "\".");
  const fs::path temp = fs::path(root_) / (std::string(kActiveFile) + ".tmp");
  {
    std::ofstream out(temp, std::ios::trunc);
    out << id << "\n";
    if (!out) return fv::Status::Error(fv::kIoError, "Could not write " + temp.string());
  }
  fs::rename(temp, active, ec);
  if (ec) return fv::Status::Error(fv::kIoError, "Could not set the active pack: " + ec.message());
  return fv::Status::Ok();
}

fv::Status PackStore::Import(const std::string& zip_path, PackEntry* out,
                             std::vector<std::string>* problems,
                             const std::function<bool(double)>& progress) {
  namespace pk = fv::pack;
  std::vector<std::string> local_problems;
  if (problems == nullptr) problems = &local_problems;
  problems->clear();

  fv::ZipReader zip;
  if (!zip.Open(zip_path).ok())
    return Refuse(fv::kInvalidArg, "This file is not a Pippin pack: it is not a zip archive.");
  std::string prefix;
  if (!FindPackPrefix(zip.entries(), &prefix))
    return Refuse(fv::kInvalidArg, "This file is not a Pippin pack: it has no pack.json.");

  std::error_code ec;
  fs::create_directories(root_, ec);
  if (ec) return Refuse(fv::kIoError, "Could not create " + root_ + ": " + ec.message());
  const fs::space_info space = fs::space(root_, ec);
  if (!ec && space.available < zip.total_uncompressed_size()) {
    const uint64_t mb = (zip.total_uncompressed_size() + (1 << 20) - 1) >> 20;
    return Refuse(fv::kIoError, "Not enough free space: the pack needs " +
                                    std::to_string(mb) + " MB.");
  }

  RemoveStaleScratch(root_);
  const fs::path staging = ScratchDir(root_, "import");
  ScratchGuard staging_guard(staging);
  const uint64_t total = std::max<uint64_t>(zip.total_uncompressed_size(), 1);
  fv::Status s = zip.ExtractAll(staging.string(), [&](uint64_t done, uint64_t) {
    return !progress || progress(double(done) / double(total));
  });
  zip.Close();
  if (s.code == fv::kInterrupted) return s;
  if (!s.ok())
    return Refuse(s.code == fv::kInvalidArg ? fv::kInvalidArg : fv::kIoError,
                  "This pack could not be unpacked: " + s.message);
  const fs::path pack_dir = prefix.empty() ? staging : staging / prefix.substr(0, prefix.size() - 1);
  RemoveFinderLitter(staging);

  pk::PackManifest manifest;
  s = pk::ReadManifest(pack_dir.string(), &manifest);
  // ParseManifest refuses any format but its own as kUnsupported.
  if (s.code == fv::kUnsupported)
    return Refuse(fv::kUnsupported, "This pack was made by a different Pack Builder (" +
                                        s.message + "). Update the app to open it.");
  if (!s.ok()) return Refuse(fv::kInvalidArg, "This pack's pack.json does not read: " + s.message);
  if (manifest.id.empty()) return Refuse(fv::kInvalidArg, "This pack's pack.json has no id.");
  const PackEntry bundled = Bundled();
  if (!bundled.dir.empty() && manifest.id == bundled.id)
    return Refuse(fv::kInvalidArg, bundled.name + " is built into the app already.");

  pk::ValidateOptions options;
  options.check_hashes = true;
  if (!pk::ValidatePack(pack_dir.string(), options, problems).ok()) {
    std::ostringstream why;
    why << "This pack is damaged";
    if (!problems->empty()) why << ": " << problems->front();
    if (problems->size() > 1) why << " (and " << problems->size() - 1 << " more)";
    why << ".";
    return Refuse(fv::kInvalidArg, why.str());
  }

  // Swap in by rename so the store never lists a half-written pack. An
  // installed pack with this id may live under another folder name.
  fs::path target = fs::path(root_) / InstallFolder(manifest.id);
  for (const auto& old : Installed())
    if (old.id == manifest.id) target = old.dir;
  const fs::path retired = ScratchDir(root_, "removing");
  ScratchGuard retired_guard(retired);
  if (fs::exists(target, ec)) {
    fs::rename(target, retired, ec);
    if (ec) return Refuse(fv::kIoError, "Could not replace the installed pack: " + ec.message());
  }
  fs::rename(pack_dir, target, ec);
  if (ec) {
    std::error_code restore;
    if (fs::exists(retired, restore)) fs::rename(retired, target, restore);
    return Refuse(fv::kIoError, "Could not install the pack: " + ec.message());
  }
  if (!ReadEntry(target, out))
    return Refuse(fv::kInternal, "The installed pack does not read back from " + target.string());
  return fv::Status::Ok();
}

fv::Status PackStore::Remove(const std::string& id) {
  if (id == Bundled().id)
    return Refuse(fv::kInvalidArg, "The pack built into the app cannot be removed.");
  for (const auto& pack : Installed()) {
    if (pack.id != id) continue;
    std::error_code ec;
    // Renamed first so a removal cut short is never listed as a pack.
    const fs::path retired = ScratchDir(root_, "removing");
    fs::rename(pack.dir, retired, ec);
    if (ec) return Refuse(fv::kIoError, "Could not remove " + pack.name + ": " + ec.message());
    // A stale `active` naming a missing pack already falls back to the bundled one.
    if (ReadActiveId(root_) == id) fs::remove(fs::path(root_) / kActiveFile, ec);
    fs::remove_all(retired, ec);
    return fv::Status::Ok();
  }
  return Refuse(fv::kNotFound, "No installed pack has the id \"" + id + "\".");
}

std::string PackStore::DataDir(const PackEntry& pack, const std::string& documents) {
  if (pack.bundled) return documents;
  return (fs::path(documents) / "Packs" / SafeComponent(pack.id)).string();
}

}  // namespace pippin
