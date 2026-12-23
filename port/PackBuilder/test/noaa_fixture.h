// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * Recorded NOAA CO-OPS replies for the tide tests (test/noaa/, recorded with
 * fetch_tides_harness.py --record; the station list is trimmed to coastal
 * South Carolina and Georgia). No test touches the network.
 */
#ifndef FV_PACK_NOAA_FIXTURE_H_
#define FV_PACK_NOAA_FIXTURE_H_

#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "fv_pack_tides.h"

namespace fv {
namespace pack {
namespace test {

/** 2026-12-10 00:00 UTC, the fetch date of the recorded expected file. */
inline constexpr int64_t kFixtureNow = 1796860800;

/** Serves the recorded replies by URL and counts requests. */
class NoaaFixture {
 public:
  /// With `synthetic_hilo`, any hilo request gets alternating extremes over its
  /// dates instead of a recording, so any span can be fetched.
  explicit NoaaFixture(bool synthetic_hilo = false) : synthetic_hilo_(synthetic_hilo) {
    const std::string dir = FV_NOAA_FIXTURES;
    std::ifstream in(dir + "/index.json");
    const nlohmann::json index = nlohmann::json::parse(in);
    for (auto it = index.begin(); it != index.end(); ++it)
      files_[it.key()] = dir + "/" + it.value().get<std::string>();
  }

  /// The transport; `requests()` counts its calls, `urls()` lists them.
  HttpGet Http() {
    return [this](const std::string& url, std::string* body) {
      urls_.push_back(url);
      if (synthetic_hilo_ && url.find("interval=hilo") != std::string::npos) {
        *body = SyntheticHilo(url);
        return Status::Ok();
      }
      auto it = files_.find(url);
      if (it == files_.end()) return Status::Error(kNotFound, "no recorded reply");
      std::ifstream f(it->second, std::ios::binary);
      std::stringstream ss;
      ss << f.rdbuf();
      *body = ss.str();
      return Status::Ok();
    };
  }

  size_t requests() const { return urls_.size(); }
  const std::vector<std::string>& urls() const { return urls_; }

  /// Options with this transport, the fixture clock and no delay.
  NoaaTideOptions Options(const std::string& cache_dir = std::string()) {
    NoaaTideOptions o;
    o.http = Http();
    o.cache_dir = cache_dir;
    o.now = [] { return kFixtureNow; };
    o.request_delay_ms = 0;
    return o;
  }

 private:
  /// Lows at 00:00 and 12:25 of each day of the request, highs between.
  static std::string SyntheticHilo(const std::string& url) {
    auto param = [&](const char* key) {
      const size_t at = url.find(key);
      return url.substr(at + std::strlen(key), 8);
    };
    const std::string begin = param("begin_date="), end = param("end_date=");
    int y, m, d;
    std::sscanf(begin.c_str(), "%4d%2d%2d", &y, &m, &d);
    std::string out = "{\"predictions\": [";
    bool first = true;
    for (int guard = 0; guard < 400; ++guard) {
      char day[16], stamp[16];
      std::snprintf(stamp, sizeof stamp, "%04d%02d%02d", y, m, d);
      std::snprintf(day, sizeof day, "%04d-%02d-%02d", y, m, d);
      const char* times[] = {"00:00", "06:12", "12:25", "18:37"};
      for (int k = 0; k < 4; ++k) {
        out += first ? "" : ", ";
        first = false;
        out += std::string("{\"t\": \"") + day + " " + times[k] + "\", \"v\": \"" +
               (k % 2 ? "1.520" : "-0.030") + "\", \"type\": \"" + (k % 2 ? "H" : "L") + "\"}";
      }
      if (end == stamp) break;
      static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
      const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
      if (++d > kDays[m - 1] + (m == 2 && leap)) {
        d = 1;
        if (++m > 12) {
          m = 1;
          ++y;
        }
      }
    }
    return out + "]}";
  }

  bool synthetic_hilo_;
  std::map<std::string, std::string> files_;
  std::vector<std::string> urls_;
};

/** A transport that always fails, as with no network. */
inline HttpGet Offline() {
  return [](const std::string&, std::string*) { return Status::Error(kIoError, "offline"); };
}

}  // namespace test
}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_NOAA_FIXTURE_H_
