// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_desk_map_options.h — the built-in Map ▸ Options pages, and the Route
/// page's routing section of Overlay ▸ Options.
///
/// Each is a `MapOptionsSource` over a small `app::Properties` whose keys are
/// the ones peregrine.ini already documents for the family, so a value set in
/// the dialog and one written by hand are the same setting.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "fv_desk_options.h"

namespace fv {
namespace desk {

/// DTED elevation breakpoints, in feet, from "2500, 5000, …": the whole
/// numbers present (rounded half to even), ascending, the lowest five kept.
/// Unparsable parts are skipped; an empty result means FalconView's defaults.
/// The same reading PythonView gives `dted.elevation_bands_ft`.
std::vector<int> ParseElevationBands(const std::string& text);

/// The canonical spelling of `feet`: "2500,5000,7500".
std::string FormatElevationBands(const std::vector<int>& feet);

/// A `mariner.*` depth in metres: empty leaves `out` unset; false when
/// `text` is not a non-negative number.
bool ParseMarinerDepth(const std::string& text, std::optional<double>* out);

/// A `mariner.*` switch: 1/on/yes/true or 0/off/no/false, any case; empty
/// leaves `out` unset; false for anything else.
bool ParseMarinerFlag(const std::string& text, std::optional<bool>* out);

/// Elevation: `dted.elevation_bands_ft`, applied with
/// `SetDtedShadedElevationBands`.
MapOptionsSource ElevationMapOptions();

/// DNC: `geosym.data_dir`, `geosym.brightness`, `geosym.contrast`, applied
/// with `SetVectorMapConfig`.
MapOptionsSource DncMapOptions();

/// ENC: `enc.data_dir`, `enc.show_meta_objects` and the `mariner.*` keys,
/// which DNC is drawn with too.
MapOptionsSource EncMapOptions();

/// OpenStreetMap: `osm.style`, empty draws with `DefaultOsmStyle()`;
/// `osm.style_dark`, the dark style Pippin packs carry, which the map itself
/// does not draw with outside a pack session; and what
/// tiles are built from `.osm.pbf` with: the program (`osm_tiles.tilemaker`,
/// `osm_tiles.tilemaker_dir`) and its files (`osm_tiles.profile`,
/// `osm_tiles.config`), which the desk reads itself. A Reload action
/// (`kOsmReloadStyleKey`) after Style sheet re-reads the drawn style with
/// `ReloadOsmStyle`; `style_reloaded` runs when it parsed, to redraw.
MapOptionsSource OsmMapOptions(std::function<void()> style_reloaded = nullptr);

/// The OpenStreetMap page's Reload action.
inline constexpr char kOsmReloadStyleKey[] = "osm.reload_style";

/// The app-wide "Data" page: `geotrans.data_dir`, the GeoTrans datum and
/// ellipsoid tables (ellips.dat, 3_param.dat, 7_param.dat, egm96.grd).
MapOptionsSource DataOptions();

/// The Magnifier page: the lens chart (0 next finer, 1 same) and the starting
/// magnification (0 2×, 1 4×, 2 8×), passed to `changed` on Apply and at load.
MapOptionsSource MagnifierOptions(std::function<void(int chart, int zoom)> changed);

/// Points GeoTrans at `dir` by setting `MSPCCS_DATA`. Empty leaves a set
/// `MSPCCS_DATA` as it is, else uses `<AppDataDir()>/geotrans` when present.
/// GeoTrans reads its tables once per process, so a change after the first
/// coordinate conversion takes effect on the next launch.
void SetGeoTransDataDir(const std::string& dir);

/// The directory of data shipped with the app: `geotrans/` (datum tables),
/// `osm-styles/` (style sheets) and `basemap/` (whole-world background maps). The mac bundle's Resources, or
/// `<prefix>/share/peregrine` on Linux. Process-wide; set before settings load.
void SetAppDataDir(const std::string& dir);
std::string AppDataDir();

/// `<AppDataDir()>/osm-styles/osm-bike-style.json`, or "" when it is not there.
std::string DefaultOsmStyle();

/// `<AppDataDir()>/pack-builder/bike-weights-city.json`, or "" when it is not
/// there, which routes with the compiled-in weights.
std::string DefaultRouteRules();

/// `<AppDataDir()>/basemap/tiros3` with symbolic links resolved, or "" when it
/// is not there: the map a first launch opens on.
std::string DefaultBasemapDir();

/// The Route page's Routing section: `routing.graph`, `routing.rules` and
/// `routing.profile`, which the shell's one planner reads rather than each
/// route. `changed` runs after the new values are in the settings.
MapOptionsSource RoutingOptions(std::function<void()> changed);

/// The Moving Map page: the feed (demo, recorded track, NMEA over TCP or UDP)
/// and how the map follows the ship, all `movingmap.*`. `changed` runs after
/// the new values are in the settings.
MapOptionsSource MovingMapOptions(std::function<void()> changed);

/// Every built-in source, in no particular order (map-group pages follow the
/// map group table; app-wide pages come after them). `osm_style_reloaded`
/// goes to `OsmMapOptions`.
std::vector<MapOptionsSource> BuiltinMapOptions(std::function<void()> osm_style_reloaded = nullptr);

}  // namespace desk
}  // namespace fv
