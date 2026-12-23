// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * @file fv_route_key.h
 * The route key's rows: a style sheet's legend entries priced by a route
 * profile, with the tier, sentence and setting each row adjusts. Shared by
 * the shells' map keys; swatches and on-map state are the shell's own.
 */

#ifndef FV_ROUTE_KEY_H_
#define FV_ROUTE_KEY_H_

#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "fv_route_legend.h"
#include "fv_route_rules.h"
#include "fvkit/style/maplibre_style.h"

namespace fv {

/// A modifier row's specimen costed on one road class.
struct RouteKeyOnRoad {
  /// The key's name for the class, e.g. "Busy road".
  std::string label;
  std::string tier_word;
  /// -1 when the profile excludes the way.
  int tier_rank = -1;
  /// NaN when the profile excludes the way.
  double factor = std::numeric_limits<double>::quiet_NaN();
};

/// One legend entry with its routing fields. The routing fields keep their
/// defaults (empty, -1, NaN, no setting kind) when there is no profile or
/// the entry carries no OSM tags.
struct RouteKeyRow {
  std::string id;
  std::string label;
  std::string detail;
  std::string sentence;
  std::string terms;
  std::string tier_word;
  /// -1 when excluded or not costed.
  int tier_rank = -1;
  /// NaN when excluded or not costed.
  double factor = std::numeric_limits<double>::quiet_NaN();
  /// The setting the row's slider adjusts; empty when the row has none.
  std::string setting_id;
  /// The setting's kind under the shipped profile; unset when not costed.
  std::optional<routing::CostTermKind> setting_kind;
  bool locked = false;
  std::string lock_reason;
  /// With no setting id, the modifier and condition settings that applied.
  std::vector<std::string> term_setting_ids;
  /// The slider's stop words, best first; empty when the row has no slider.
  std::vector<std::string> stop_words;
  /// The stop of the profile in use and of the shipped profile; -1 with no slider.
  int stop = -1;
  int default_stop = -1;
  std::vector<RouteKeyOnRoad> on_roads;
};

/// One legend group and its rows, in legend order.
struct RouteKeyGroup {
  std::string title;
  std::string subtitle;
  std::vector<RouteKeyRow> rows;
};

/**
 * The key for `legend` under `profile`, the profile in use (the rider's
 * adjustments applied). Lock state and default stops come from `shipped`,
 * the rule file's own profile; a null `shipped` means `profile` is shipped.
 * `app` names the app in the row sentences. A null `profile` gives rows
 * with only id, label and detail.
 */
std::vector<RouteKeyGroup> BuildRouteKey(const std::vector<MapLibreLegendGroup>& legend,
                                         const routing::RouteProfile* profile,
                                         const routing::RouteProfile* shipped,
                                         const std::string& app);

}  // namespace fv

#endif  // FV_ROUTE_KEY_H_
