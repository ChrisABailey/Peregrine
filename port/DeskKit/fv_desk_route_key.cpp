// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_desk_route_key.h"

#include <nlohmann/json.hpp>

#include <utility>

#include "fv_desk_user_settings.h"

namespace fv {
namespace desk {

namespace {

using json = nlohmann::json;

/// The app the row sentences name.
constexpr char kAppName[] = "Peregrine";

}  // namespace

bool ParseStopChoices(const std::string& text, routing::LegendStopChoices* out) {
  const json doc = json::parse(text, nullptr, /*allow_exceptions=*/false);
  if (!doc.is_object()) return false;
  routing::LegendStopChoices parsed;
  for (auto it = doc.begin(); it != doc.end(); ++it) {
    if (!it.value().is_number_integer()) return false;
    parsed[it.key()] = it.value().get<int>();
  }
  *out = std::move(parsed);
  return true;
}

std::string FormatStopChoices(const routing::LegendStopChoices& choices) {
  json doc = json::object();
  for (const auto& [setting, stop] : choices) doc[setting] = stop;
  return doc.dump();
}

bool RouteKeyInputs::operator==(const RouteKeyInputs& o) const {
  return has_route == o.has_route && profile == o.profile && rules == o.rules &&
         style == o.style && coloring == o.coloring && slope_reason == o.slope_reason;
}

void RouteKeyModel::SetStore(UserSettings* store) {
  store_ = store;
  if (store == nullptr) return;
  std::map<std::string, routing::LegendStopChoices> loaded;
  const std::string prefix = kRouteAdjustmentsPrefix;
  for (const std::string& key : store->Keys()) {
    if (key.compare(0, prefix.size(), prefix) != 0 || key.size() == prefix.size()) continue;
    routing::LegendStopChoices choices;
    if (ParseStopChoices(store->Get(key), &choices) && !choices.empty())
      loaded[key.substr(prefix.size())] = std::move(choices);
  }
  if (loaded == adjustments_) return;
  adjustments_ = std::move(loaded);
  Rebuild();
  ++generation_;
}

bool RouteKeyModel::Update(const RouteKeyInputs& in) {
  if (in == in_) return false;
  in_ = in;
  Rebuild();
  ++generation_;
  return true;
}

void RouteKeyModel::Rebuild() {
  groups_.clear();
  if (!in_.has_route || in_.style == nullptr) return;
  const routing::RouteProfile* shipped =
      in_.rules != nullptr ? in_.rules->Find(in_.profile) : nullptr;
  const routing::RouteProfile* profile = shipped;
  routing::RouteProfile adjusted;
  const auto it = adjustments_.find(in_.profile);
  if (shipped != nullptr && it != adjustments_.end()) {
    routing::ProfileOverrides overrides;
    // Positions the rules no longer accept show the shipped profile, as the planner plans it.
    if (routing::OverridesFromStops(*shipped, it->second, &overrides).ok() &&
        !overrides.empty() && routing::ApplyOverrides(*shipped, overrides, &adjusted).ok())
      profile = &adjusted;
  }
  const std::vector<RouteKeyGroup> key =
      BuildRouteKey(in_.style->legend(), profile, shipped, kAppName);
  groups_.reserve(key.size());
  for (const RouteKeyGroup& g : key) {
    RouteKeyEntryGroup out{g.title, g.subtitle, {}};
    out.rows.reserve(g.rows.size());
    for (const RouteKeyRow& r : g.rows) {
      RouteKeyEntry e;
      e.row = r;
      e.adjusted = r.stop >= 0 && r.stop != r.default_stop;
      e.has_swatch = r.tier_rank >= 0;
      if (e.has_swatch) e.swatch = RouteOverlay::TierColor(r.tier_rank);
      out.rows.push_back(std::move(e));
    }
    groups_.push_back(std::move(out));
  }
}

void RouteKeyModel::Persist(const std::string& profile) {
  if (store_ == nullptr) return;
  const std::string key = kRouteAdjustmentsPrefix + profile;
  const auto it = adjustments_.find(profile);
  if (it == adjustments_.end()) store_->Erase(key);
  else store_->Set(key, FormatStopChoices(it->second));
}

Status RouteKeyModel::SetStop(size_t group, size_t row, int stop) {
  if (!in_.has_route) return Status::Error(kNotFound, "There is no route to adjust.");
  if (group >= groups_.size() || row >= groups_[group].rows.size())
    return Status::Error(kNotFound, "The route key has no such row.");
  const RouteKeyRow& r = groups_[group].rows[row].row;
  if (r.locked)
    return Status::Error(kUnsupported,
                         r.lock_reason.empty() ? "\"" + r.label + "\" is locked." : r.lock_reason);
  if (r.setting_id.empty() || r.stop_words.empty())
    return Status::Error(kUnsupported, "\"" + r.label + "\" has no setting to adjust.");
  if (stop < 0 || stop >= static_cast<int>(r.stop_words.size()))
    return Status::Error(kInvalidArg, "No such position on the slider.");
  const std::string setting = r.setting_id;
  const int default_stop = r.default_stop;
  routing::LegendStopChoices& choices = adjustments_[in_.profile];
  if (stop == default_stop) choices.erase(setting);
  else choices[setting] = stop;
  if (choices.empty()) adjustments_.erase(in_.profile);
  Persist(in_.profile);
  Rebuild();
  ++generation_;
  return Status::Ok();
}

Status RouteKeyModel::Reset() {
  if (!in_.has_route) return Status::Error(kNotFound, "There is no route to adjust.");
  if (adjustments_.erase(in_.profile) == 0) return Status::Ok();
  Persist(in_.profile);
  Rebuild();
  ++generation_;
  return Status::Ok();
}

}  // namespace desk
}  // namespace fv
