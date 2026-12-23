// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_ini_schema.h"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <regex>
#include <sstream>

#include <nlohmann/json.hpp>

#include "fv_pack_job.h"

using nlohmann::json;

namespace fv {
namespace pack {
namespace {

std::string Trim(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

Status ReadText(const std::string& path, std::string* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return Status::Error(kNotFound, "cannot open " + path);
  std::ostringstream ss;
  ss << in.rdbuf();
  *out = ss.str();
  return Status::Ok();
}

bool ParseTier(const std::string& s, IniTier* out) {
  if (s == "build") *out = IniTier::kBuild;
  else if (s == "pack") *out = IniTier::kPack;
  else if (s == "app") *out = IniTier::kApp;
  else return false;
  return true;
}

bool ParseType(const std::string& s, IniType* out) {
  static const std::pair<const char*, IniType> kNames[] = {
      {"bool", IniType::kBool},     {"int", IniType::kInt},       {"real", IniType::kReal},
      {"string", IniType::kString}, {"path", IniType::kPath},     {"bounds", IniType::kBounds},
      {"enum", IniType::kEnum},     {"real_list", IniType::kRealList}};
  for (const auto& n : kNames) {
    if (s == n.first) {
      *out = n.second;
      return true;
    }
  }
  return false;
}

bool IsQuotedType(IniType t) {
  return t == IniType::kString || t == IniType::kPath || t == IniType::kBounds ||
         t == IniType::kEnum;
}

/** A JSON default or choice value as the pippin.ini literal for its type. */
bool LiteralFromJson(IniType type, const json& v, std::string* out) {
  if (IsQuotedType(type)) {
    if (!v.is_string()) return false;
    *out = "\"" + v.get<std::string>() + "\"";
    return true;
  }
  switch (type) {
    case IniType::kBool:
      if (!v.is_boolean()) return false;
      *out = v.get<bool>() ? "true" : "false";
      return true;
    case IniType::kInt:
      if (!v.is_number_integer()) return false;
      *out = v.dump();
      return true;
    case IniType::kReal:
      if (!v.is_number()) return false;
      *out = v.dump();
      return true;
    case IniType::kRealList: {
      if (!v.is_array() || v.empty()) return false;
      std::string s;
      for (const json& x : v) {
        if (!x.is_number()) return false;
        if (!s.empty()) s += ", ";
        s += x.dump();
      }
      *out = s;
      return true;
    }
    default:
      return false;
  }
}

bool ParseNumber(const std::string& text, double* out) {
  std::string t = Trim(text);
  if (t.empty()) return false;
  char* end = nullptr;
  errno = 0;
  double v = std::strtod(t.c_str(), &end);
  if (errno != 0 || end != t.c_str() + t.size()) return false;
  *out = v;
  return true;
}

bool Unquote(const std::string& literal, std::string* out) {
  std::string t = Trim(literal);
  if (t.size() < 2 || t.front() != '"' || t.back() != '"') return false;
  std::string inner = t.substr(1, t.size() - 2);
  if (inner.find('"') != std::string::npos) return false;
  *out = inner;
  return true;
}

Status Bad(const IniKeySpec& spec, const std::string& why) {
  return Status::Error(kInvalidArg, spec.key + ": " + why);
}

std::string Number(double v) {
  std::ostringstream ss;
  ss << v;
  return ss.str();
}

Status CheckRange(const IniKeySpec& spec, double v) {
  if ((spec.min && v < *spec.min) || (spec.max && v > *spec.max)) {
    std::string range = spec.min && spec.max ? Number(*spec.min) + " to " + Number(*spec.max)
                        : spec.min           ? "at least " + Number(*spec.min)
                                             : "at most " + Number(*spec.max);
    if (!spec.unit.empty()) range += " " + spec.unit;
    return Bad(spec, "must be " + range);
  }
  return Status::Ok();
}

}  // namespace

const IniKeySpec* IniSchema::Find(const std::string& key) const {
  for (const IniKeySpec& k : keys) {
    if (k.key == key) return &k;
  }
  return nullptr;
}

std::vector<const IniKeySpec*> IniSchema::KeysOnPage(const std::string& page) const {
  std::vector<const IniKeySpec*> out;
  for (const IniKeySpec& k : keys) {
    if (k.page == page) out.push_back(&k);
  }
  return out;
}

Status ParseIniSchema(const std::string& text, IniSchema* out) {
  json doc = json::parse(text, nullptr, false);
  if (doc.is_discarded() || !doc.is_object()) {
    return Status::Error(kInvalidArg, "the ini schema is not a JSON object");
  }
  IniSchema schema;
  schema.format = doc.value("format", 0);
  if (schema.format != 1) return Status::Error(kInvalidArg, "unsupported ini schema format");

  for (const json& p : doc.value("pages", json::array())) {
    IniPage page;
    page.id = p.value("id", "");
    page.title = p.value("title", "");
    page.requires_input = p.value("requires", "");
    if (page.id.empty()) return Status::Error(kInvalidArg, "an ini schema page has no id");
    schema.pages.push_back(page);
  }

  for (const json& k : doc.value("keys", json::array())) {
    IniKeySpec spec;
    spec.key = k.value("key", "");
    const size_t dot = spec.key.find('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == spec.key.size()) {
      return Status::Error(kInvalidArg, "ini schema key is not section.name: " + spec.key);
    }
    if (schema.Find(spec.key)) return Bad(spec, "listed twice");
    if (!ParseTier(k.value("tier", ""), &spec.tier)) return Bad(spec, "unknown tier");
    if (!ParseType(k.value("type", ""), &spec.type)) return Bad(spec, "unknown type");
    spec.label = k.value("label", "");
    spec.help = k.value("help", "");
    spec.unit = k.value("unit", "");
    spec.page = k.value("page", "");
    spec.optional = k.value("optional", false);
    spec.choices_from = k.value("choices_from", "");
    if (k.contains("min")) spec.min = k["min"].get<double>();
    if (k.contains("max")) spec.max = k["max"].get<double>();
    if (k.contains("default")) {
      std::string lit;
      if (!LiteralFromJson(spec.type, k["default"], &lit)) return Bad(spec, "default has the wrong type");
      spec.default_literal = lit;
    }
    for (const json& c : k.value("choices", json::array())) {
      IniChoice choice;
      if (!LiteralFromJson(spec.type == IniType::kEnum ? IniType::kEnum : spec.type, c.value("value", json()),
                           &choice.value)) {
        return Bad(spec, "a choice has the wrong type");
      }
      choice.label = c.value("label", "");
      choice.requires_input = c.value("requires", "");
      spec.choices.push_back(choice);
    }
    if (spec.type == IniType::kEnum && spec.choices.empty() && spec.choices_from.empty()) {
      return Bad(spec, "an enum needs choices or choices_from");
    }
    if (!spec.choices_from.empty() && spec.choices_from != "rules.profiles") {
      return Bad(spec, "unknown choices_from");
    }
    if (spec.tier == IniTier::kPack && spec.page.empty()) return Bad(spec, "a pack key needs a page");
    if (spec.tier != IniTier::kPack && !spec.page.empty()) return Bad(spec, "only pack keys have a page");
    if (!spec.page.empty()) {
      bool known = false;
      for (const IniPage& p : schema.pages) known = known || p.id == spec.page;
      if (!known) return Bad(spec, "unknown page " + spec.page);
    }
    if (spec.default_literal) {
      Status st = CheckIniValue(spec, *spec.default_literal);
      if (!st.ok()) return Bad(spec, "default: " + st.message);
    }
    schema.keys.push_back(spec);
  }

  for (const json& u : doc.value("untemplated", json::array())) {
    const std::string key = u.value("key", "");
    if (key.empty()) return Status::Error(kInvalidArg, "an untemplated entry has no key");
    if (schema.Find(key)) return Status::Error(kInvalidArg, key + " is both a key and untemplated");
    schema.untemplated.push_back(key);
  }
  *out = std::move(schema);
  return Status::Ok();
}

Status ReadIniSchema(const std::string& path, IniSchema* out) {
  std::string text;
  Status st = ReadText(path, &text);
  if (!st.ok()) return st;
  return ParseIniSchema(text, out);
}

Status CheckIniValue(const IniKeySpec& spec, const std::string& literal,
                     const std::vector<std::string>& profiles) {
  const std::string t = Trim(literal);
  std::string text;
  if (IsQuotedType(spec.type) && !Unquote(t, &text)) return Bad(spec, "wants a quoted string");

  switch (spec.type) {
    case IniType::kBool:
      if (t != "true" && t != "false") return Bad(spec, "wants true or false");
      return Status::Ok();
    case IniType::kInt: {
      double v = 0.0;
      if (!ParseNumber(t, &v) || t.find_first_of(".eE") != std::string::npos) {
        return Bad(spec, "wants a whole number");
      }
      if (!spec.choices.empty()) {
        for (const IniChoice& c : spec.choices) {
          if (c.value == t) return Status::Ok();
        }
        return Bad(spec, "not one of the choices");
      }
      return CheckRange(spec, v);
    }
    case IniType::kReal: {
      double v = 0.0;
      if (!ParseNumber(t, &v)) return Bad(spec, "wants a number");
      return CheckRange(spec, v);
    }
    case IniType::kRealList: {
      std::stringstream ss(t);
      std::string part;
      int n = 0;
      while (std::getline(ss, part, ',')) {
        double v = 0.0;
        if (!ParseNumber(part, &v)) return Bad(spec, "wants numbers separated by commas");
        ++n;
      }
      if (n == 0) return Bad(spec, "wants at least one number");
      return Status::Ok();
    }
    case IniType::kPath:
      if (text.empty()) return Bad(spec, "wants a path");
      if (text.front() == '/' || text.find("..") != std::string::npos ||
          (text.size() > 1 && text[1] == ':')) {
        return Bad(spec, "wants a path inside the pack");
      }
      return Status::Ok();
    case IniType::kBounds: {
      PackBounds b;
      Status st = ParseBounds(text, &b);
      return st.ok() ? st : Bad(spec, st.message);
    }
    case IniType::kEnum:
      for (const IniChoice& c : spec.choices) {
        if (c.value == t) return Status::Ok();
      }
      if (spec.choices_from == "rules.profiles") {
        if (profiles.empty()) return Status::Ok();
        for (const std::string& p : profiles) {
          if (p == text) return Status::Ok();
        }
        return Bad(spec, "not a profile in the routing rules");
      }
      return Bad(spec, "not one of the choices");
    case IniType::kString:
      return Status::Ok();
  }
  return Status::Ok();
}

std::string IniTextFromLiteral(const IniKeySpec& spec, const std::string& literal) {
  std::string text;
  if (IsQuotedType(spec.type) && Unquote(literal, &text)) return text;
  return Trim(literal);
}

Status IniLiteralFromText(const IniKeySpec& spec, const std::string& text, std::string* literal,
                          const std::vector<std::string>& profiles) {
  std::string lit = Trim(text);
  if (IsQuotedType(spec.type)) {
    if (text.find('"') != std::string::npos) return Bad(spec, "may not contain a double quote");
    lit = "\"" + (spec.type == IniType::kString ? text : Trim(text)) + "\"";
  }
  Status st = CheckIniValue(spec, lit, profiles);
  if (!st.ok()) return st;
  *literal = lit;
  return Status::Ok();
}

bool SameIniValue(const IniKeySpec& spec, const std::string& a, const std::string& b) {
  const std::string ta = Trim(a), tb = Trim(b);
  if (spec.type == IniType::kInt || spec.type == IniType::kReal) {
    double va = 0.0, vb = 0.0;
    return ParseNumber(ta, &va) && ParseNumber(tb, &vb) && va == vb;
  }
  if (spec.type == IniType::kRealList) {
    std::stringstream sa(ta), sb(tb);
    std::string pa, pb;
    while (true) {
      const bool more_a = static_cast<bool>(std::getline(sa, pa, ','));
      const bool more_b = static_cast<bool>(std::getline(sb, pb, ','));
      if (more_a != more_b) return false;
      if (!more_a) return true;
      double va = 0.0, vb = 0.0;
      if (!ParseNumber(pa, &va) || !ParseNumber(pb, &vb) || va != vb) return false;
    }
  }
  return ta == tb;
}

Status ReadIniTemplateKeys(const std::string& path, std::vector<IniTemplateKey>* out) {
  std::ifstream in(path);
  if (!in) return Status::Error(kNotFound, "cannot open " + path);
  static const std::regex kCommented(R"(^#\s*([a-z_][a-z0-9_]*)\s*=\s*(.+)$)");
  std::vector<IniTemplateKey> keys;
  std::string section, line;
  while (std::getline(in, line)) {
    const std::string t = Trim(line);
    if (t.empty()) continue;
    if (t.front() == '[' && t.back() == ']') {
      section = t.substr(1, t.size() - 2);
      continue;
    }
    IniTemplateKey k;
    if (t.front() == '#') {
      std::smatch m;
      if (!std::regex_match(t, m, kCommented)) continue;
      k.key = section + "." + m[1].str();
      k.literal = Trim(m[2].str());
      k.commented = true;
    } else {
      const size_t eq = t.find('=');
      if (eq == std::string::npos) continue;
      k.key = section + "." + Trim(t.substr(0, eq));
      k.literal = Trim(t.substr(eq + 1));
    }
    if (section.empty()) {
      return Status::Error(kInvalidArg, path + ": key outside a section: " + t);
    }
    keys.push_back(k);
  }
  *out = std::move(keys);
  return Status::Ok();
}

Status ReadRuleProfiles(const std::string& rules_path, std::vector<std::string>* out) {
  std::string text;
  Status st = ReadText(rules_path, &text);
  if (!st.ok()) return st;
  json doc = json::parse(text, nullptr, /*allow_exceptions=*/false, /*ignore_comments=*/true);
  if (doc.is_discarded() || !doc.contains("profiles") || !doc["profiles"].is_object()) {
    return Status::Error(kInvalidArg, rules_path + ": no profiles object");
  }
  std::vector<std::string> names;
  for (auto it = doc["profiles"].begin(); it != doc["profiles"].end(); ++it) {
    names.push_back(it.key());
  }
  *out = std::move(names);
  return Status::Ok();
}

}  // namespace pack
}  // namespace fv
