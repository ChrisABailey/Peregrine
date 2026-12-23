// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_ini_schema.h — the pippin.ini schema (port/apps/Pippin/pippin-ini.schema.json):
 * each key's tier, type, default and limits, and checks of a value against them.
 * The pack builder's settings pages are generated from it (PB8 in
 * port/pack-builder-plan.md).
 */
#ifndef FV_PACK_INI_SCHEMA_H_
#define FV_PACK_INI_SCHEMA_H_

#include <optional>
#include <string>
#include <vector>

#include "fvkit/geo.h"

namespace fv {
namespace pack {

/** Who sets a key: the build job, the pack author, or nobody (the template's value stands). */
enum class IniTier { kBuild, kPack, kApp };

/** How a key's value is written in pippin.ini. */
enum class IniType {
  kBool,      ///< true / false
  kInt,       ///< bare integer
  kReal,      ///< bare number
  kString,    ///< double-quoted text
  kPath,      ///< double-quoted pack-relative path
  kBounds,    ///< double-quoted "w,s,e,n"
  kEnum,      ///< double-quoted text, one of `choices` (or of the rules file's profiles)
  kRealList,  ///< bare numbers separated by commas
};

/** One allowed value of a key; `value` is the literal as written in pippin.ini. */
struct IniChoice {
  std::string value;
  std::string label;
  std::string requires_input;  ///< job input the choice needs ("graph"); empty = always offered
};

/** One key of pippin.ini. Literals are the text after '=' exactly as the file writes it. */
struct IniKeySpec {
  std::string key;  ///< dotted, "section.name"
  IniTier tier = IniTier::kApp;
  IniType type = IniType::kString;
  std::optional<std::string> default_literal;
  std::string label;
  std::string help;
  std::string unit;
  std::string page;  ///< settings page id; empty for keys with no control
  std::optional<double> min;
  std::optional<double> max;
  std::vector<IniChoice> choices;
  std::string choices_from;  ///< "rules.profiles": the routing rules file's profile names
  bool optional = false;     ///< may be left unset; the template carries it commented out

  std::string Section() const { return key.substr(0, key.find('.')); }
};

/** A settings page; `requires_input` names the job input it needs ("tides"). */
struct IniPage {
  std::string id;
  std::string title;
  std::string requires_input;
};

struct IniSchema {
  int format = 0;
  std::vector<IniPage> pages;
  std::vector<IniKeySpec> keys;
  /// Keys the app reads that the template deliberately leaves out.
  std::vector<std::string> untemplated;

  /** The spec for a dotted key, or null. */
  const IniKeySpec* Find(const std::string& key) const;
  /** The keys on one page, in schema order. */
  std::vector<const IniKeySpec*> KeysOnPage(const std::string& page) const;
};

/** Parses the schema JSON. kInvalidArg names the first bad entry. */
Status ParseIniSchema(const std::string& json, IniSchema* out);
/** Reads and parses a schema file. */
Status ReadIniSchema(const std::string& path, IniSchema* out);

/**
 * Checks a pippin.ini literal against a key's type, choices and range. `profiles`
 * are the allowed values of a `choices_from: rules.profiles` key; empty skips that check.
 */
Status CheckIniValue(const IniKeySpec& spec, const std::string& literal,
                     const std::vector<std::string>& profiles = {});

/** A literal as an editor shows it: quotes removed from quoted types, otherwise unchanged. */
std::string IniTextFromLiteral(const IniKeySpec& spec, const std::string& literal);

/**
 * The pippin.ini literal for what an editor field holds (quoted where the type is),
 * checked with `CheckIniValue`. A quote inside a string is refused.
 */
Status IniLiteralFromText(const IniKeySpec& spec, const std::string& text, std::string* literal,
                          const std::vector<std::string>& profiles = {});

/** True when two valid literals of a key mean the same value ("1.0" and "1", "1,2" and "1, 2"). */
bool SameIniValue(const IniKeySpec& spec, const std::string& a, const std::string& b);

/** One `key = value` line of a pippin.ini; `commented` for a `# key = value` line. */
struct IniTemplateKey {
  std::string key;  ///< dotted
  std::string literal;
  bool commented = false;
};

/**
 * The key lines of a pippin.ini in file order, including commented-out ones.
 * A comment counts as a key line only when it is exactly `# name = value`.
 */
Status ReadIniTemplateKeys(const std::string& path, std::vector<IniTemplateKey>* out);

/** The profile names in a routing rules file (JSONC), for `choices_from: rules.profiles`. */
Status ReadRuleProfiles(const std::string& rules_path, std::vector<std::string>* out);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_INI_SCHEMA_H_
