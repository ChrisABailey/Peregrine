// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_tides.h — a pack's tide table fetched from NOAA CO-OPS: the nearest
 * tide-prediction station to the area, and its high/low predictions written
 * as port/tools/fetch_tides.py writes them (`peregrine-tides/1`, read by
 * fv::nav::TideTable). HTTP goes through an injected `HttpGet`;
 * fv_pack_http_curl.h supplies one over libcurl.
 */
#ifndef FV_PACK_TIDES_H_
#define FV_PACK_TIDES_H_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "fv_pack_job.h"

namespace fv {
namespace pack {

/** GETs `url` into `body`; an error for a failed request or a non-2xx reply. */
using HttpGet = std::function<Status(const std::string& url, std::string* body)>;

/** The farthest a station may be from the area's centre when the job names none. */
inline constexpr double kTideStationMaxKm = 25.0;

/** One entry of NOAA's tide-prediction station list. */
struct NoaaStation {
  std::string id;
  std::string name;
  double lat = 0.0;
  double lon = 0.0;
};

/** The station a job's tides come from. */
struct TideStationChoice {
  NoaaStation station;
  double distance_km = 0.0;  ///< from the area's centre
};

/** How NOAA is reached. */
struct NoaaTideOptions {
  HttpGet http;  ///< null: a NOAA job fails with "no network transport"
  /// Holds the station list and fetched tables by station and span; "" = no cache.
  /// A cached entry is used without a request.
  std::string cache_dir;
  /// Unix seconds, for the span and the `fetched` date; null = the system clock.
  std::function<int64_t()> now;
  int request_delay_ms = 250;  ///< pause between the year requests of one fetch
  /// Checked between requests; false stops with kInterrupted. Null = never stop.
  std::function<bool()> proceed;
};

/** The URL of NOAA's tide-prediction station list. */
std::string NoaaStationsUrl();

/** Parses the station list JSON; entries without a position are skipped. */
Status ParseNoaaStations(const std::string& json, std::vector<NoaaStation>* out);

/** The station list, from the cache or fetched (and then cached). */
Status LoadNoaaStations(const NoaaTideOptions& options, std::vector<NoaaStation>* out);

/** Great-circle distance in km. */
double GreatCircleKm(const GeoPoint& a, const GeoPoint& b);

/**
 * The station for an area centred on `centre`: `wanted` when non-empty (kNotFound
 * when the list lacks it; no distance check), else the nearest, which must be
 * within kTideStationMaxKm (kOutOfCoverage naming the nearest otherwise).
 */
Status ChooseTideStation(const std::vector<NoaaStation>& stations, const GeoPoint& centre,
                         const std::string& wanted, TideStationChoice* out);

/** LoadNoaaStations then ChooseTideStation for the centre of `bounds`. */
Status ResolveTideStation(const PackBounds& bounds, const std::string& wanted,
                          const NoaaTideOptions& options, TideStationChoice* out);

/** The span a pack fetches: the current UTC year and the next four. */
void NoaaTideYears(const NoaaTideOptions& options, int* first_year, int* last_year);

/**
 * The tides.json text for `station` over UTC years [first_year, last_year], as
 * fetch_tides.py writes it for `years = first-last`, from the cache or NOAA
 * (and then cached).
 */
Status FetchNoaaTides(const std::string& station, int first_year, int last_year,
                      const NoaaTideOptions& options, std::string* json_text);

/** A double as Python's repr() prints it: shortest round trip, "1.0", "1e-05". */
std::string PythonFloatRepr(double v);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_TIDES_H_
