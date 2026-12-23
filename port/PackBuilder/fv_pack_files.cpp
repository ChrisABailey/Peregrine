// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_files.h"

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include <nlohmann/json.hpp>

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

Status WriteText(const std::string& path, const std::string& text) {
  std::error_code ec;
  fs::create_directories(fs::path(path).parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return Status::Error(kIoError, "cannot write " + path);
  out << text;
  return out ? Status::Ok() : Status::Error(kIoError, "write failed: " + path);
}

std::string Trim(const std::string& s) {
  const auto b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return {};
  const auto e = s.find_last_not_of(" \t\r\n");
  return s.substr(b, e - b + 1);
}

}  // namespace

Status CopyIntoPack(const std::string& src, const std::string& pack_dir, const std::string& dst_rel) {
  if (!fs::is_regular_file(src)) return Status::Error(kNotFound, "no such file: " + src);
  const fs::path dst = fs::path(pack_dir) / dst_rel;
  std::error_code ec;
  fs::create_directories(dst.parent_path(), ec);
  fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
  if (ec) return Status::Error(kIoError, "copy " + src + " -> " + dst.string() + ": " + ec.message());
  return Status::Ok();
}

Status CopyStyle(const std::string& src, const std::string& pack_dir, const std::string& dst_rel,
                 std::vector<std::string>* written) {
  std::string text;
  Status st = ReadText(src, &text);
  if (!st.ok()) return st;
  json style = json::parse(text, nullptr, false);
  if (style.is_discarded() || !style.is_object()) {
    return Status::Error(kInvalidArg, src + " is not a JSON style");
  }
  const std::string sprite = style.value("sprite", std::string());
  if (!sprite.empty()) {
    if (sprite.rfind("http://", 0) == 0 || sprite.rfind("https://", 0) == 0 ||
        sprite.rfind("mapbox://", 0) == 0) {
      return Status::Error(kUnsupported, src + " names a remote sprite " + sprite +
                                             "; Pippin reads only local sheets");
    }
    const fs::path base = fs::path(sprite).is_absolute()
                              ? fs::path(sprite)
                              : (fs::path(src).parent_path() / sprite).lexically_normal();
    const std::string sheet = base.filename().string();
    const std::string rel = "symbols/" + sheet;
    for (const char* suffix : {"", "@2x"}) {
      const std::string png = base.string() + suffix + ".png";
      const std::string idx = base.string() + suffix + ".json";
      const bool has_png = fs::is_regular_file(png), has_idx = fs::is_regular_file(idx);
      if (!has_png && !has_idx && *suffix) continue;  // no @2x sheet is fine
      if (!has_png || !has_idx) {
        return Status::Error(kNotFound, "sprite sheet " + base.string() + suffix +
                                            " needs both .png and .json (named by " + src + ")");
      }
      for (const auto& [from, ext] : {std::pair{png, ".png"}, std::pair{idx, ".json"}}) {
        const std::string to = rel + suffix + ext;
        st = CopyIntoPack(from, pack_dir, to);
        if (!st.ok()) return st;
        if (written) written->push_back(to);
      }
    }
    if (sprite != rel) {
      style["sprite"] = rel;
      text = style.dump(2) + "\n";
    }
  }
  st = WriteText((fs::path(pack_dir) / dst_rel).string(), text);
  if (st.ok() && written) written->push_back(dst_rel);
  return st;
}

Status WritePackIni(const std::string& template_path, const std::map<std::string, std::string>& set,
                    const std::vector<std::string>& drop, const std::string& dst) {
  std::string text;
  Status st = ReadText(template_path, &text);
  if (!st.ok()) return st;
  const std::set<std::string> dropped(drop.begin(), drop.end());
  std::set<std::string> seen;
  std::string out, section;
  bool skipping = false;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    const std::string s = Trim(line);
    if (s.size() >= 2 && s.front() == '[' && s.back() == ']') {
      section = s.substr(1, s.size() - 2);
      skipping = dropped.count(section) > 0;
    }
    if (skipping) continue;
    const auto eq = s.find('=');
    if (eq != std::string::npos && s[0] != '#' && s[0] != ';') {
      const std::string key = Trim(s.substr(0, eq));
      const std::string dotted = section + "." + key;
      if (dropped.count(dotted)) continue;
      auto it = set.find(dotted);
      if (it != set.end()) {
        line = key + " = " + it->second;
        seen.insert(dotted);
      }
    } else if (s.size() > 1 && s[0] == '#') {
      // An optional key ships as `# name = example`; setting it uncomments the line.
      const std::string body = Trim(s.substr(1));
      const auto ceq = body.find('=');
      const std::string key = ceq == std::string::npos ? std::string() : Trim(body.substr(0, ceq));
      const bool is_name = !key.empty() && key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") ==
                                               std::string::npos;
      auto it = is_name ? set.find(section + "." + key) : set.end();
      if (it != set.end() && !dropped.count(it->first)) {
        line = key + " = " + it->second;
        seen.insert(it->first);
      }
    }
    out += line;
    out += '\n';
  }
  std::vector<std::string> unknown;
  for (const auto& [k, v] : set) {
    const std::string sec = k.substr(0, k.find('.'));
    if (!seen.count(k) && !dropped.count(k) && !dropped.count(sec)) unknown.push_back(k);
  }
  if (!unknown.empty()) {
    std::string names;
    for (const auto& k : unknown) names += (names.empty() ? "" : ", ") + k;
    return Status::Error(kInvalidArg, template_path + " has no " + names + " to set");
  }
  return WriteText(dst, out);
}

}  // namespace pack
}  // namespace fv
