// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * @file fv_desk_route_key.h
 * The Route Key window's model: the base map style's legend priced by the
 * current route's profile (`fv::BuildRouteKey`), the rider's slider
 * positions per profile, kept in the user settings, and the route's
 * colour-by choice.
 */
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "fv_route_key.h"
#include "fv_route_legend.h"
#include "fv_route_overlay.h"
#include "fv_route_rules.h"
#include "fvkit/canvas/canvas.h"
#include "fvkit/geo.h"
#include "fvkit/style/maplibre_style.h"

namespace fv {
namespace desk {

class UserSettings;

/// User settings key prefix; the profile name follows it, and the value is
/// a JSON object of setting id to stop index.
inline constexpr char kRouteAdjustmentsPrefix[] = "routing.adjustments.";

/// Parses `{"<setting id>": <stop>, ...}`. False for anything else, leaving
/// `out` untouched.
bool ParseStopChoices(const std::string& text, routing::LegendStopChoices* out);
/// The JSON object `ParseStopChoices` reads, keys sorted.
std::string FormatStopChoices(const routing::LegendStopChoices& choices);

/// One row of the key as the window shows it.
struct RouteKeyEntry {
  /// Label, detail, sentence, tier word, slider stop words, stop, default
  /// stop, lock state and the setting the slider adjusts.
  RouteKeyRow row;
  /// The slider sits off the shipped profile's stop.
  bool adjusted = false;
  /// The route's path-type halo colour for the row's tier
  /// (`RouteOverlay::TierColor`); no swatch when the profile excludes the way.
  bool has_swatch = false;
  FvColor swatch;
};

struct RouteKeyEntryGroup {
  std::string title;
  std::string subtitle;
  std::vector<RouteKeyEntry> rows;
};

/// What the key is built from, taken from the current route by the Desk.
struct RouteKeyInputs {
  /// False: no route, and the key is empty.
  bool has_route = false;
  /// The profile the route is priced with.
  std::string profile;
  std::shared_ptr<const routing::RouteRules> rules;
  /// The base map style whose legend lists the rows; null lists none.
  std::shared_ptr<const MapLibreStyleEngine> style;
  RouteColoring coloring = RouteColoring::kPlain;
  /// Why Slope cannot be chosen; empty when it can.
  std::string slope_reason;

  bool operator==(const RouteKeyInputs& o) const;
  bool operator!=(const RouteKeyInputs& o) const { return !(*this == o); }
};

/**
 * The route key's rows and the slider positions behind them. Positions are
 * kept per profile name; with a store set they are read from and written to
 * its `routing.adjustments.<profile>` keys. Not thread-safe; UI thread.
 */
class RouteKeyModel {
 public:
  /// Takes every profile's positions from `store` and writes changes back to
  /// it. Null keeps them in memory only.
  void SetStore(UserSettings* store);
  /// Slider positions by profile name; a profile without any is absent.
  const std::map<std::string, routing::LegendStopChoices>& adjustments() const {
    return adjustments_;
  }

  /// Rebuilds the rows when `in` differs from the last inputs. True when
  /// the key changed.
  bool Update(const RouteKeyInputs& in);

  /// Bumped by every change to the rows, the profile or the colour-by state.
  uint64_t generation() const { return generation_; }
  bool has_route() const { return in_.has_route; }
  const std::string& profile() const { return in_.profile; }
  const std::vector<RouteKeyEntryGroup>& groups() const { return groups_; }
  RouteColoring coloring() const { return in_.coloring; }
  bool slope_enabled() const { return in_.slope_reason.empty(); }
  const std::string& slope_reason() const { return in_.slope_reason; }
  /// The current profile has slider positions to reset.
  bool adjusted() const { return adjustments_.count(in_.profile) != 0; }

  /// Moves the slider of row `row` in group `group` to `stop` for the
  /// current profile; the shipped stop clears the setting's position.
  /// kNotFound for no route or no such row; kUnsupported for a row without
  /// a slider or a locked one; kInvalidArg for a stop out of range.
  Status SetStop(size_t group, size_t row, int stop);
  /// Clears the current profile's slider positions. kNotFound without a route.
  Status Reset();

 private:
  void Rebuild();
  /// Writes the current profile's positions to the store, erasing the key
  /// when there are none.
  void Persist(const std::string& profile);

  UserSettings* store_ = nullptr;
  std::map<std::string, routing::LegendStopChoices> adjustments_;
  RouteKeyInputs in_;
  std::vector<RouteKeyEntryGroup> groups_;
  uint64_t generation_ = 0;
};

}  // namespace desk
}  // namespace fv
