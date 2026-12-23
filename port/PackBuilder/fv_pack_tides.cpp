// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_tides.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using ojson = nlohmann::ordered_json;

namespace fv {
namespace pack {

namespace {

constexpr char kDataGetter[] = "https://api.tidesandcurrents.noaa.gov/api/prod/datagetter";
constexpr char kMdapi[] = "https://api.tidesandcurrents.noaa.gov/mdapi/prod/webapi/stations/";
constexpr char kApplication[] = "Peregrine";
constexpr int kPadDays = 2;
constexpr char kStationsCacheName[] = "noaa-stations-tidepredictions.json";

// MARK: Civil dates (proleptic Gregorian, days since 1970-01-01)

int64_t DaysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

void CivilFromDays(int64_t z, int* y, int* m, int* d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const int64_t doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  *d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  *m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  *y = static_cast<int>(yoe + era * 400 + (*m <= 2));
}

int64_t FloorDiv(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }

std::string Yyyymmdd(int64_t days) {
  int y, m, d;
  CivilFromDays(days, &y, &m, &d);
  char buf[16];
  std::snprintf(buf, sizeof buf, "%04d%02d%02d", y, m, d);
  return buf;
}

int64_t Now(const NoaaTideOptions& o) {
  if (o.now) return o.now();
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// MARK: Python's json.dumps(indent=1, separators=(",", ": ")), ensure_ascii

void PyString(const std::string& s, std::string* out) {
  *out += '"';
  auto u4 = [out](unsigned v) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "\\u%04x", v);
    *out += buf;
  };
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      switch (c) {
        case '"': *out += "\\\""; break;
        case '\\': *out += "\\\\"; break;
        case '\n': *out += "\\n"; break;
        case '\r': *out += "\\r"; break;
        case '\t': *out += "\\t"; break;
        case '\b': *out += "\\b"; break;
        case '\f': *out += "\\f"; break;
        default:
          if (c < 0x20) {
            u4(c);
          } else {
            *out += static_cast<char>(c);
          }
      }
      ++i;
      continue;
    }
    // Non-ASCII as \uXXXX, above the BMP as a surrogate pair.
    int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
    unsigned cp = c & (len == 4 ? 0x07 : len == 3 ? 0x0F : 0x1F);
    for (int k = 1; k < len && i + k < s.size(); ++k)
      cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    i += len;
    if (cp >= 0x10000) {
      cp -= 0x10000;
      u4(0xD800 + (cp >> 10));
      u4(0xDC00 + (cp & 0x3FF));
    } else {
      u4(cp);
    }
  }
  *out += '"';
}

void PyDump(const ojson& v, int level, std::string* out) {
  const std::string pad(static_cast<size_t>(level + 1), ' ');
  const std::string close(static_cast<size_t>(level), ' ');
  switch (v.type()) {
    case ojson::value_t::object: {
      if (v.empty()) {
        *out += "{}";
        return;
      }
      *out += "{\n";
      bool first = true;
      for (auto it = v.begin(); it != v.end(); ++it) {
        if (!first) *out += ",\n";
        first = false;
        *out += pad;
        PyString(it.key(), out);
        *out += ": ";
        PyDump(it.value(), level + 1, out);
      }
      *out += "\n" + close + "}";
      return;
    }
    case ojson::value_t::array: {
      if (v.empty()) {
        *out += "[]";
        return;
      }
      *out += "[\n";
      for (size_t i = 0; i < v.size(); ++i) {
        if (i) *out += ",\n";
        *out += pad;
        PyDump(v[i], level + 1, out);
      }
      *out += "\n" + close + "]";
      return;
    }
    case ojson::value_t::string: PyString(v.get<std::string>(), out); return;
    case ojson::value_t::boolean: *out += v.get<bool>() ? "true" : "false"; return;
    case ojson::value_t::number_float: *out += PythonFloatRepr(v.get<double>()); return;
    case ojson::value_t::number_integer:
    case ojson::value_t::number_unsigned: *out += v.dump(); return;
    default: *out += "null"; return;
  }
}

// MARK: Requests and the cache

/** GETs and parses a NOAA JSON reply; NOAA reports some failures as {"error": ...}. */
Status GetJson(const NoaaTideOptions& o, const std::string& url, ojson* doc, std::string* raw = nullptr) {
  if (!o.http) return Status::Error(kUnsupported, "no network transport: this build cannot reach NOAA");
  std::string body;
  Status st = o.http(url, &body);
  if (!st.ok()) {
    st.message = url + ": " + st.message;
    return st;
  }
  *doc = ojson::parse(body, nullptr, false);
  if (doc->is_discarded() || !doc->is_object())
    return Status::Error(kIoError, url + ": the reply is not a JSON object");
  if (auto e = doc->find("error"); e != doc->end()) {
    std::string msg = e->dump();
    if (e->is_object() && e->contains("message") && (*e)["message"].is_string())
      msg = (*e)["message"].get<std::string>();
    return Status::Error(kIoError, url + ": " + msg);
  }
  if (raw) *raw = std::move(body);
  return Status::Ok();
}

bool ReadText(const std::string& path, std::string* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::stringstream ss;
  ss << in.rdbuf();
  *out = ss.str();
  return true;
}

/** Writes beside the target and renames, so a reader never sees half a file. Best effort. */
void WriteCache(const std::string& dir, const std::string& name, const std::string& text) {
  if (dir.empty()) return;
  std::error_code ec;
  fs::create_directories(dir, ec);
  const fs::path target = fs::path(dir) / name;
  const fs::path tmp = target.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return;
    out << text;
    if (!out) return;
  }
  fs::rename(tmp, target, ec);
  if (ec) fs::remove(tmp, ec);
}

bool ValidStationId(const std::string& id) {
  return !id.empty() && id.size() <= 32 &&
         std::all_of(id.begin(), id.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)); });
}

/** fetch_tides.py's station_block(): name, position and a subordinate station's offsets. */
Status StationBlock(const std::string& station, const NoaaTideOptions& o, ojson* out) {
  ojson doc;
  Status st = GetJson(o, kMdapi + station + ".json?expand=tidepredoffsets", &doc);
  if (!st.ok()) return st;
  auto list = doc.find("stations");
  if (list == doc.end() || !list->is_array() || list->empty() || !(*list)[0].is_object())
    return Status::Error(kNotFound, "NOAA has no station " + station);
  const ojson& s = (*list)[0];
  auto get = [](const ojson& obj, const char* key) {
    auto it = obj.find(key);
    return it == obj.end() ? ojson(nullptr) : *it;
  };
  ojson b = ojson::object();
  b["id"] = get(s, "id");
  b["name"] = get(s, "name");
  b["lat"] = get(s, "lat");
  b["lon"] = get(s, "lng");
  ojson off = get(s, "tidePredOffsets");
  if (!off.is_object()) off = ojson::object();
  if (get(off, "type") == ojson("S")) {
    b["type"] = "subordinate";
    b["reference_id"] = get(off, "refStationId");
    ojson o2 = ojson::object();
    o2["high_time_min"] = get(off, "timeOffsetHighTide");
    o2["low_time_min"] = get(off, "timeOffsetLowTide");
    o2["high_height"] = get(off, "heightOffsetHighTide");
    o2["low_height"] = get(off, "heightOffsetLowTide");
    o2["height_type"] = get(off, "heightAdjustedType");
    b["offsets"] = o2;
  } else {
    b["type"] = "harmonic";
  }
  *out = std::move(b);
  return Status::Ok();
}

struct Extreme {
  double height = 0.0;
  std::string kind;
};

/** fetch_tides.py's fetch_hilo() for [begin, end] (days since the epoch), into `rows` by time. */
Status FetchHilo(const std::string& station, int64_t begin, int64_t end, const NoaaTideOptions& o,
                 std::map<int64_t, Extreme>* rows) {
  // The parameter order is urlencode's over fetch_tides.py's dict.
  const std::string url = std::string(kDataGetter) +
                          "?product=predictions&interval=hilo&datum=MLLW&time_zone=gmt&units=metric"
                          "&format=json&station=" + station + "&application=" + kApplication +
                          "&begin_date=" + Yyyymmdd(begin) + "&end_date=" + Yyyymmdd(end);
  ojson doc;
  Status st = GetJson(o, url, &doc);
  if (!st.ok()) return st;
  auto preds = doc.find("predictions");
  if (preds == doc.end() || !preds->is_array())
    return Status::Error(kIoError, url + ": the reply has no predictions");
  for (const ojson& p : *preds) {
    const std::string t = p.value("t", std::string());
    const std::string v = p.value("v", std::string());
    int y, mo, d, h, mi;
    char tail = 0;
    if (std::sscanf(t.c_str(), "%4d-%2d-%2d %2d:%2d%c", &y, &mo, &d, &h, &mi, &tail) != 5)
      return Status::Error(kIoError, url + ": bad prediction time " + t);
    char* stop = nullptr;
    const double height = std::strtod(v.c_str(), &stop);
    if (v.empty() || *stop != '\0') return Status::Error(kIoError, url + ": bad prediction height " + v);
    const int64_t secs = DaysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60;
    (*rows)[secs] = Extreme{height, p.value("type", std::string())};
  }
  return Status::Ok();
}

}  // namespace

std::string PythonFloatRepr(double v) {
  if (std::isnan(v)) return "nan";
  if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
  char buf[64];
  const auto r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::scientific);
  const std::string sci(buf, r.ptr);  // e.g. "-1.07e+00"
  const size_t e = sci.find('e');
  std::string mant = sci.substr(0, e);
  const int exp10 = std::atoi(sci.c_str() + e + 1);
  std::string sign;
  if (!mant.empty() && mant[0] == '-') {
    sign = "-";
    mant.erase(0, 1);
  }
  std::string digits;
  for (char c : mant)
    if (c != '.') digits += c;
  const int decpt = exp10 + 1;  // value = 0.digits * 10^decpt
  if (decpt > 16 || decpt < -3) {
    std::string out = sign + digits.substr(0, 1);
    if (digits.size() > 1) out += "." + digits.substr(1);
    char eb[16];
    std::snprintf(eb, sizeof eb, "e%c%02d", exp10 < 0 ? '-' : '+', std::abs(exp10));
    return out + eb;
  }
  std::string out;
  if (decpt <= 0) {
    out = "0." + std::string(static_cast<size_t>(-decpt), '0') + digits;
  } else if (static_cast<size_t>(decpt) >= digits.size()) {
    out = digits + std::string(static_cast<size_t>(decpt) - digits.size(), '0') + ".0";
  } else {
    out = digits.substr(0, static_cast<size_t>(decpt)) + "." + digits.substr(static_cast<size_t>(decpt));
  }
  return sign + out;
}

std::string NoaaStationsUrl() {
  return "https://api.tidesandcurrents.noaa.gov/mdapi/prod/webapi/stations.json?type=tidepredictions";
}

Status ParseNoaaStations(const std::string& text, std::vector<NoaaStation>* out) {
  const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
  if (doc.is_discarded() || !doc.is_object()) return Status::Error(kIoError, "the station list is not JSON");
  auto list = doc.find("stations");
  if (list == doc.end() || !list->is_array()) return Status::Error(kIoError, "the station list has no stations");
  out->clear();
  for (const auto& s : *list) {
    if (!s.is_object()) continue;
    auto lat = s.find("lat");
    auto lng = s.find("lng");
    auto id = s.find("id");
    if (lat == s.end() || lng == s.end() || id == s.end() || !lat->is_number() || !lng->is_number() ||
        !id->is_string())
      continue;
    NoaaStation st;
    st.id = id->get<std::string>();
    if (auto n = s.find("name"); n != s.end() && n->is_string()) st.name = n->get<std::string>();
    st.lat = lat->get<double>();
    st.lon = lng->get<double>();
    out->push_back(std::move(st));
  }
  return Status::Ok();
}

Status LoadNoaaStations(const NoaaTideOptions& options, std::vector<NoaaStation>* out) {
  std::string text;
  if (!options.cache_dir.empty() &&
      ReadText((fs::path(options.cache_dir) / kStationsCacheName).string(), &text) &&
      ParseNoaaStations(text, out).ok() && !out->empty())
    return Status::Ok();
  ojson doc;
  Status st = GetJson(options, NoaaStationsUrl(), &doc, &text);
  if (!st.ok()) return st;
  st = ParseNoaaStations(text, out);
  if (!st.ok()) return st;
  if (out->empty()) return Status::Error(kIoError, "NOAA's station list is empty");
  WriteCache(options.cache_dir, kStationsCacheName, text);
  return Status::Ok();
}

double GreatCircleKm(const GeoPoint& a, const GeoPoint& b) {
  constexpr double kEarthKm = 6371.0088;
  constexpr double kRad = 3.14159265358979323846 / 180.0;
  const double dlat = (b.lat - a.lat) * kRad;
  const double dlon = (b.lon - a.lon) * kRad;
  const double h = std::sin(dlat / 2) * std::sin(dlat / 2) +
                   std::cos(a.lat * kRad) * std::cos(b.lat * kRad) * std::sin(dlon / 2) * std::sin(dlon / 2);
  return 2.0 * kEarthKm * std::asin(std::min(1.0, std::sqrt(h)));
}

Status ChooseTideStation(const std::vector<NoaaStation>& stations, const GeoPoint& centre,
                         const std::string& wanted, TideStationChoice* out) {
  if (!wanted.empty()) {
    for (const NoaaStation& s : stations) {
      if (s.id != wanted) continue;
      *out = TideStationChoice{s, GreatCircleKm(centre, GeoPoint{s.lat, s.lon})};
      return Status::Ok();
    }
    return Status::Error(kNotFound, "NOAA lists no tide-prediction station " + wanted);
  }
  const NoaaStation* best = nullptr;
  double best_km = 0.0;
  for (const NoaaStation& s : stations) {
    const double km = GreatCircleKm(centre, GeoPoint{s.lat, s.lon});
    if (!best || km < best_km) {
      best = &s;
      best_km = km;
    }
  }
  if (!best) return Status::Error(kNotFound, "NOAA's station list is empty");
  if (best_km > kTideStationMaxKm) {
    char line[256];
    std::snprintf(line, sizeof line,
                  "No NOAA tide station within %.0f km of the area; the nearest is %s (%s), %.1f km away.",
                  kTideStationMaxKm, best->name.c_str(), best->id.c_str(), best_km);
    return Status::Error(kOutOfCoverage, line);
  }
  *out = TideStationChoice{*best, best_km};
  return Status::Ok();
}

Status ResolveTideStation(const PackBounds& bounds, const std::string& wanted,
                          const NoaaTideOptions& options, TideStationChoice* out) {
  if (!bounds.Valid()) return Status::Error(kInvalidArg, "no area to find a tide station for");
  if (!wanted.empty() && !ValidStationId(wanted))
    return Status::Error(kInvalidArg, "a NOAA station id is letters and digits: " + wanted);
  std::vector<NoaaStation> stations;
  const Status st = LoadNoaaStations(options, &stations);
  if (!st.ok()) return st;
  return ChooseTideStation(stations, bounds.Center(), wanted, out);
}

void NoaaTideYears(const NoaaTideOptions& options, int* first_year, int* last_year) {
  int y, m, d;
  CivilFromDays(FloorDiv(Now(options), 86400), &y, &m, &d);
  *first_year = y;
  *last_year = y + 4;
}

Status FetchNoaaTides(const std::string& station, int first_year, int last_year,
                      const NoaaTideOptions& options, std::string* json_text) {
  if (!ValidStationId(station)) return Status::Error(kInvalidArg, "a NOAA station id is letters and digits: " + station);
  if (last_year < first_year) return Status::Error(kInvalidArg, "the tide years run backwards");
  const std::string cache_name =
      "noaa-" + station + "-" + std::to_string(first_year) + "-" + std::to_string(last_year) + ".json";
  if (!options.cache_dir.empty() && ReadText((fs::path(options.cache_dir) / cache_name).string(), json_text))
    return Status::Ok();

  const int64_t span_begin = DaysFromCivil(first_year, 1, 1);
  const int64_t span_end = DaysFromCivil(last_year + 1, 1, 1);
  std::map<int64_t, Extreme> rows;
  // One request per calendar year at most: the API caps a hilo request at a year.
  int64_t chunk = span_begin - kPadDays;
  const int64_t last_day = span_end - 1 + kPadDays;
  while (chunk <= last_day) {
    if (options.proceed && !options.proceed()) return Status::Error(kInterrupted, "cancelled");
    int y, m, d;
    CivilFromDays(chunk, &y, &m, &d);
    const int64_t chunk_end = std::min(DaysFromCivil(y, 12, 31), last_day);
    const Status st = FetchHilo(station, chunk, chunk_end, options, &rows);
    if (!st.ok()) return st;
    chunk = chunk_end + 1;
    if (chunk <= last_day && options.request_delay_ms > 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(options.request_delay_ms));
  }

  ojson block;
  const Status st = StationBlock(station, options, &block);
  if (!st.ok()) return st;
  int ty, tm, td;
  CivilFromDays(FloorDiv(Now(options), 86400), &ty, &tm, &td);
  char today[16];
  std::snprintf(today, sizeof today, "%04d-%02d-%02d", ty, tm, td);

  ojson doc = ojson::object();
  doc["format"] = "peregrine-tides/1";
  doc["source"] = "NOAA CO-OPS tide predictions (public domain)";
  doc["fetched"] = today;
  doc["station"] = block;
  doc["datum"] = "MLLW";
  doc["units"] = "m";
  doc["valid_from"] = span_begin * 86400;
  doc["valid_until"] = span_end * 86400;
  std::string head;
  PyDump(doc, 0, &head);
  head.resize(head.size() - 2);  // drop "\n}"

  std::string out = head + ",\n \"extremes\": [\n";
  bool first = true;
  for (const auto& [t, e] : rows) {
    if (!first) out += ",\n";
    first = false;
    out += "  [" + std::to_string(t) + ", " + PythonFloatRepr(e.height) + ", \"" + e.kind + "\"]";
  }
  out += "\n ]\n}\n";
  WriteCache(options.cache_dir, cache_name, out);
  *json_text = std::move(out);
  return Status::Ok();
}

}  // namespace pack
}  // namespace fv
