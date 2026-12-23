// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_route_key.h"

namespace fv {
namespace {

int TierRankOf(const routing::RouteProfile& profile, const routing::LegendCost& cost) {
  return cost.excluded ? -1 : profile.TierRank(cost.factor);
}

/// Fills `row`'s routing fields from the entry's tags.
void CostRow(const routing::RouteProfile& profile, const routing::RouteProfile& shipped,
             const std::vector<routing::OsmTag>& tags, const std::string& app,
             RouteKeyRow* row) {
  const routing::LegendCost cost = routing::CostOfTags(profile, tags);
  row->sentence = routing::LegendSentence(profile, cost, app);
  row->terms = routing::LegendTermsLine(cost);
  row->tier_word = routing::LegendTierWord(profile, cost);
  row->tier_rank = TierRankOf(profile, cost);
  if (!cost.excluded) row->factor = cost.factor;

  // Lock and default come from the shipped profile: a rider's Never is not a
  // legal exclusion.
  const routing::LegendCost base =
      &profile == &shipped ? cost : routing::CostOfTags(shipped, tags);
  const std::string& id = base.setting.setting;
  const routing::CostTermKind kind = base.setting.kind;
  row->setting_id = id;
  row->setting_kind = kind;
  row->locked = base.locked;
  row->lock_reason = base.lock_reason;
  if (id.empty()) {
    for (const routing::CostTerm& t : base.terms) {
      if (t.kind == routing::CostTermKind::kModifier ||
          t.kind == routing::CostTermKind::kCondition)
        row->term_setting_ids.push_back(t.setting);
    }
  }
  double shipped_value = 0.0;
  double adjusted_value = 0.0;
  if (!row->locked && routing::ProfileSetting(shipped, id, &shipped_value) &&
      routing::ProfileSetting(profile, id, &adjusted_value)) {
    for (const routing::LegendStop& st : routing::LegendStops(kind))
      row->stop_words.push_back(st.word);
    row->default_stop = routing::LegendStopOf(kind, shipped_value);
    row->stop = routing::LegendStopOf(kind, adjusted_value);
  }
  for (const routing::LegendOnRoad& r : routing::ModifierOnRoads(profile, tags)) {
    RouteKeyOnRoad on;
    on.label = r.label;
    on.tier_word = routing::LegendTierWord(profile, r.cost);
    on.tier_rank = TierRankOf(profile, r.cost);
    if (!r.cost.excluded) on.factor = r.cost.factor;
    row->on_roads.push_back(std::move(on));
  }
}

}  // namespace

std::vector<RouteKeyGroup> BuildRouteKey(const std::vector<MapLibreLegendGroup>& legend,
                                         const routing::RouteProfile* profile,
                                         const routing::RouteProfile* shipped,
                                         const std::string& app) {
  if (shipped == nullptr) shipped = profile;
  std::vector<RouteKeyGroup> groups;
  groups.reserve(legend.size());
  for (const MapLibreLegendGroup& g : legend) {
    RouteKeyGroup group;
    group.title = g.title;
    group.subtitle = g.subtitle;
    group.rows.reserve(g.entries.size());
    for (const MapLibreLegendEntry& e : g.entries) {
      RouteKeyRow row;
      row.id = e.id;
      row.label = e.label;
      row.detail = e.detail;
      if (!e.osm.empty() && profile != nullptr) {
        std::vector<routing::OsmTag> tags;
        for (const auto& kv : e.osm) tags.push_back({kv.first, kv.second});
        CostRow(*profile, *shipped, tags, app, &row);
      }
      group.rows.push_back(std::move(row));
    }
    groups.push_back(std::move(group));
  }
  return groups;
}

}  // namespace fv
