// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_road_graph.h"

// ProjectOntoSegment — header-only, and the ONE copy of "what a metre is"
// that the snap and the graph's own arc lengths have to agree on.
#include "fvkit/nav/road_snap.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "fv_osm_reader.h"
#include "fv_road_graph_beach.h"

namespace fv {
namespace routing {
namespace {

constexpr double kEarthRadiusMeters = 6371008.8;  // WGS-84 mean radius
constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
constexpr uint32_t kNoIndex = 0xFFFFFFFFu;
constexpr int32_t kNoCoord = std::numeric_limits<int32_t>::min();

/// The per-mode `no` and `private` bits of an arc's flags.
constexpr uint16_t kAccessBits = kArcNoBicycle | kArcNoFoot | kArcNoMotorVehicle |
                                 kArcPrivateBicycle | kArcPrivateFoot |
                                 kArcPrivateMotorVehicle;

const char kMagic[8] = {'F', 'V', 'R', 'O', 'A', 'D', '0', '1'};
// 1 = O4 (no turn restrictions). 2 = O5, which appends a restriction count to
// the header and a restriction table to the body. A version-1 file still
// loads and simply has no restrictions — it is a build artifact, but so is
// the hour it takes to rebuild one from a continent. 3 appends a 32-bit
// attribute word to each arc: bike provision (bits 0-2), lanes (bits 3-6),
// signed bike route network (bits 7-8), surface (bits 9-10), signal at the
// target (bit 11), unsignalled crossing at the target (bits 12-13) and at the
// source (bits 14-15), the rest reserved. Older files read it as zero, and so
// do the bits a v3 file written before they existed. 4 gives the header flags
// word meaning: with kHasElevation set, a trailing section follows the
// restrictions — per arc `uint16 climb_dm, descent_dm`, then per node
// `int32 elev_dm`.
constexpr uint32_t kFormatVersion = 4;
constexpr uint32_t kHasElevation = 1u << 0;

struct ClassInfo {
  const char* tag;
  int speed_kph;
  bool driveable;
};

// Indexed by RoadClass. Speeds are the usual defaults a router assumes for
// US roads when `maxspeed` is absent — which it is on most of OSM.
const ClassInfo kClassInfo[] = {
    {"motorway", 110, true},      {"motorway_link", 70, true},
    {"trunk", 90, true},          {"trunk_link", 60, true},
    {"primary", 80, true},        {"primary_link", 50, true},
    {"secondary", 65, true},      {"secondary_link", 45, true},
    {"tertiary", 55, true},       {"tertiary_link", 40, true},
    {"unclassified", 45, true},   {"residential", 35, true},
    {"living_street", 15, true},  {"service", 20, true},
    {"track", 20, true},          {"pedestrian", 5, false},
    {"footway", 5, false},        {"path", 5, false},
    {"cycleway", 15, false},      {"steps", 2, false},
    // A ferry's speed is a fallback only: a way carrying `duration` gets the
    // speed its own crossing time implies. 20 km/h ~ 11 knots, a small
    // vehicle ferry.
    {"ferry", 20, true},
    // Firm wet sand rides like a slow path; dry sand is walking the bike.
    {"beach", 10, false},         {"beach_access", 4, false},
};
static_assert(sizeof(kClassInfo) / sizeof(kClassInfo[0]) ==
                  static_cast<size_t>(RoadClass::kCount),
              "kClassInfo must cover every RoadClass");

// --- little-endian scalar I/O ---------------------------------------------
// Written explicitly rather than memcpy'ing structs: the file is a build
// artifact that may be produced on one machine and read on another, and a
// struct's padding is nobody's contract.

void PutU32(std::string* buf, uint32_t v) {
  char b[4] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF),
               static_cast<char>((v >> 16) & 0xFF), static_cast<char>((v >> 24) & 0xFF)};
  buf->append(b, 4);
}

void PutI32(std::string* buf, int32_t v) { PutU32(buf, static_cast<uint32_t>(v)); }

void PutI64(std::string* buf, int64_t v) {
  uint64_t u = static_cast<uint64_t>(v);
  PutU32(buf, static_cast<uint32_t>(u & 0xFFFFFFFFu));
  PutU32(buf, static_cast<uint32_t>(u >> 32));
}

void PutF32(std::string* buf, float v) {
  uint32_t u;
  std::memcpy(&u, &v, 4);
  PutU32(buf, u);
}

class Cursor {
 public:
  Cursor(const char* p, size_t n) : p_(p), end_(p + n) {}
  bool ok() const { return ok_; }
  size_t remaining() const { return static_cast<size_t>(end_ - p_); }

  uint32_t U32() {
    if (remaining() < 4) { ok_ = false; return 0; }
    const unsigned char* b = reinterpret_cast<const unsigned char*>(p_);
    p_ += 4;
    return static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) |
           (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
  }
  int32_t I32() { return static_cast<int32_t>(U32()); }
  int64_t I64() {
    uint64_t lo = U32();
    uint64_t hi = U32();
    return static_cast<int64_t>(lo | (hi << 32));
  }
  float F32() {
    uint32_t u = U32();
    float f;
    std::memcpy(&f, &u, 4);
    return f;
  }
  bool Bytes(char* out, size_t n) {
    if (remaining() < n) { ok_ = false; return false; }
    std::memcpy(out, p_, n);
    p_ += n;
    return true;
  }

 private:
  const char* p_;
  const char* end_;
  bool ok_ = true;
};

// --- tag helpers ----------------------------------------------------------

bool IsTrue(const std::string& v) { return v == "yes" || v == "true" || v == "1"; }
bool IsFalse(const std::string& v) { return v == "no" || v == "false" || v == "0"; }

// `maxspeed` in the wild: "55 mph", "50", "none", "walk", "RU:urban".
// Returns 0 when nothing usable is there, and the caller falls back to the
// class default.
int ParseMaxSpeedKph(const std::string& v) {
  size_t i = 0;
  while (i < v.size() && (v[i] == ' ' || v[i] == '\t')) ++i;
  size_t start = i;
  while (i < v.size() && v[i] >= '0' && v[i] <= '9') ++i;
  if (i == start) return v == "walk" ? 5 : 0;
  int value = std::atoi(v.substr(start, i - start).c_str());
  while (i < v.size() && v[i] == ' ') ++i;
  if (v.compare(i, 3, "mph") == 0) value = static_cast<int>(value * 1.609344 + 0.5);
  if (value < 1) return 0;
  return value > 255 ? 255 : value;
}

/// One `cycleway*` value as a provision. `separate`, `no`, `crossing` and the
/// `opposite_*` contraflow values are kNone.
BikeProvision ProvisionFromValue(const std::string* v) {
  if (v == nullptr) return BikeProvision::kNone;
  if (*v == "track") return BikeProvision::kTrack;
  if (*v == "lane" || *v == "buffered_lane" || *v == "share_busway") return BikeProvision::kLane;
  if (*v == "shared_lane") return BikeProvision::kSharedLane;
  return BikeProvision::kNone;
}

/// The provision on one side of a way: `cycleway:<side>`, else
/// `cycleway:both`, else plain `cycleway`.
BikeProvision SideProvision(const OsmWay& w, const char* side) {
  for (const std::string key : {std::string("cycleway:") + side, std::string("cycleway:both"),
                                std::string("cycleway")}) {
    if (const std::string* v = w.Find(key)) return ProvisionFromValue(v);
  }
  return BikeProvision::kNone;
}

/// A `surface` value by how it rides; kUnknown when absent or unrecognised.
RoadSurface SurfaceFromValue(const std::string* v) {
  if (v == nullptr) return RoadSurface::kUnknown;
  static const std::unordered_map<std::string, RoadSurface> kSurfaces = {
      {"paved", RoadSurface::kPaved},           {"asphalt", RoadSurface::kPaved},
      {"concrete", RoadSurface::kPaved},        {"concrete:plates", RoadSurface::kPaved},
      {"concrete:lanes", RoadSurface::kPaved},  {"paving_stones", RoadSurface::kPaved},
      {"bricks", RoadSurface::kPaved},          {"brick", RoadSurface::kPaved},
      {"wood", RoadSurface::kPaved},            {"metal", RoadSurface::kPaved},
      {"chipseal", RoadSurface::kPaved},        {"compacted", RoadSurface::kCompacted},
      {"fine_gravel", RoadSurface::kCompacted}, {"sett", RoadSurface::kCompacted},
      {"cobblestone", RoadSurface::kCompacted}, {"unhewn_cobblestone", RoadSurface::kCompacted},
      {"unpaved", RoadSurface::kRough},         {"gravel", RoadSurface::kRough},
      {"pebblestone", RoadSurface::kRough},     {"dirt", RoadSurface::kRough},
      {"earth", RoadSurface::kRough},           {"ground", RoadSurface::kRough},
      {"grass", RoadSurface::kRough},           {"grass_paver", RoadSurface::kRough},
      {"sand", RoadSurface::kRough},            {"mud", RoadSurface::kRough},
      {"rock", RoadSurface::kRough},            {"woodchips", RoadSurface::kRough},
  };
  auto it = kSurfaces.find(*v);
  return it == kSurfaces.end() ? RoadSurface::kUnknown : it->second;
}

/// Whether a node's tags mark a traffic signal: `highway=traffic_signals`, or a
/// crossing with `crossing=traffic_signals` or `crossing:signals=yes`.
bool IsTrafficSignal(const std::vector<OsmTag>& tags) {
  for (const OsmTag& t : tags) {
    if (t.key == "highway" && t.value == "traffic_signals") return true;
    if (t.key == "crossing" && t.value == "traffic_signals") return true;
    if (t.key == "crossing:signals" && t.value == "yes") return true;
  }
  return false;
}

/// How busy a road is as something to cross: trunk 3, primary 2, secondary 1,
/// anything else 0. Links count as the road they serve when they are the arc
/// being ridden, and as nothing when they are the road met (a slip lane).
uint8_t CrossingLevel(RoadClass k, bool links) {
  switch (k) {
    case RoadClass::kTrunk: return 3;
    case RoadClass::kPrimary: return 2;
    case RoadClass::kSecondary: return 1;
    case RoadClass::kTrunkLink: return links ? 3 : 0;
    case RoadClass::kPrimaryLink: return links ? 2 : 0;
    case RoadClass::kSecondaryLink: return links ? 1 : 0;
    case RoadClass::kMotorway:
    case RoadClass::kMotorwayLink: return links ? 3 : 0;
    default: return 0;
  }
}

/// `lanes`, capped at 15; 0 when absent or unreadable.
uint8_t ParseLanes(const std::string* v) {
  if (v == nullptr) return 0;
  const int n = std::atoi(v->c_str());
  return static_cast<uint8_t>(n < 0 ? 0 : (n > 15 ? 15 : n));
}

// OSM's `duration`, seconds, or 0 when there is nothing usable. The tag is
// written `hh:mm:ss` and shortened to `hh:mm` or a bare count of MINUTES —
// so "20" is twenty minutes and "0:20" is the same thing, which is the one
// trap in it. The last field may be fractional ("0:12.5").
int ParseDurationSeconds(const std::string& v) {
  double parts[3] = {0.0, 0.0, 0.0};
  int n = 0;
  size_t i = 0;
  while (i <= v.size() && n < 3) {
    size_t j = v.find(':', i);
    if (j == std::string::npos) j = v.size();
    const std::string field = v.substr(i, j - i);
    if (field.empty()) return 0;
    char* end = nullptr;
    const double value = std::strtod(field.c_str(), &end);
    if (end == field.c_str() || *end != '\0' || value < 0.0) return 0;
    parts[n++] = value;
    if (j == v.size()) break;
    i = j + 1;
    if (i > v.size()) return 0;
  }
  double seconds = 0.0;
  if (n == 1) seconds = parts[0] * 60.0;                                  // minutes
  else if (n == 2) seconds = parts[0] * 3600.0 + parts[1] * 60.0;         // h:m
  else if (n == 3) seconds = parts[0] * 3600.0 + parts[1] * 60.0 + parts[2];
  else return 0;
  if (!(seconds > 0.0)) return 0;
  return static_cast<int>(seconds + 0.5);
}

enum class EdgeDir : uint8_t { kBoth, kForward, kBackward };

struct KeptWay {
  int64_t id = 0;  // needed to match a restriction relation's from/to members
  std::vector<int64_t> refs;
  uint32_t name = 0;
  RoadClass klass = RoadClass::kNone;
  uint8_t speed_kph = 0;
  EdgeDir dir = EdgeDir::kBoth;
  uint16_t access_flags = 0;
  int duration_s = 0;  // ferries only; 0 = use the class default speed
  BikeProvision bike_fwd = BikeProvision::kNone;  // in the way's direction
  BikeProvision bike_bwd = BikeProvision::kNone;  // against it
  uint8_t lanes = 0;
  BikeRoute route_fwd = BikeRoute::kNone;  // in the way's direction
  BikeRoute route_bwd = BikeRoute::kNone;  // against it
  RoadSurface surface = RoadSurface::kUnknown;
};

struct BuiltEdge {
  int64_t way_id = 0;
  uint32_t u = 0;
  uint32_t v = 0;
  uint32_t geom_begin = 0;
  uint32_t geom_count = 0;
  uint32_t name = 0;
  float length_m = 0.0f;
  RoadClass klass = RoadClass::kNone;
  uint8_t speed_kph = 0;
  EdgeDir dir = EdgeDir::kBoth;
  uint16_t access_flags = 0;  // kArcNoBicycle / kArcNoFoot / kArcNoMotorVehicle
  BikeProvision bike_fwd = BikeProvision::kNone;
  BikeProvision bike_bwd = BikeProvision::kNone;
  uint8_t lanes = 0;
  BikeRoute route_fwd = BikeRoute::kNone;
  BikeRoute route_bwd = BikeRoute::kNone;
  RoadSurface surface = RoadSurface::kUnknown;
};

/// Beach polygons and coastline ways as pass 1 finds them, before any node is
/// resolved.
struct BeachWays {
  struct Polygon {
    std::vector<int64_t> refs;
    uint32_t name = 0;
  };
  std::vector<Polygon> polygons;
  std::vector<std::vector<int64_t>> coastlines;
  std::unordered_set<int64_t> seen;  // way ids, for overlapping extracts
};

/// True for a closed way that is a beach: `natural=beach`, or `natural=sand`
/// that is not a golf bunker.
bool IsBeachPolygon(const OsmWay& w) {
  const std::string* natural = w.Find("natural");
  if (natural == nullptr) return false;
  const bool sandy = *natural == "beach" || (*natural == "sand" && w.Find("golf") == nullptr);
  return sandy && w.refs.size() >= 4 && w.refs.front() == w.refs.back();
}

// --- OSM access, per mode --------------------------------------------------
// A generic `access` sets the default and a mode key overrides it. Getting
// that precedence right is not academic: Kiawah's whole leisure-trail network
// is `access=private` + `bicycle=yes` — private to drive, explicitly open to
// ride — so treating `access` as the last word deletes every trail on the
// island from a bicycle route.
//
// `private` is its own answer, not a synonym for `no` (O5b). A private road
// exists, connects and is the only way to reach whatever is behind it; the
// router prices it rather than pretending it is not there. `no` stays a
// denial.

enum class Access { kUnset, kAllowed, kDenied, kPrivate };

Access ParseAccess(const std::string* v) {
  if (v == nullptr) return Access::kUnset;
  if (*v == "no") return Access::kDenied;
  if (*v == "private") return Access::kPrivate;
  return Access::kAllowed;  // yes, designated, permissive, destination, ...
}

// The first key that says anything wins, so `keys` runs most specific first.
Access AccessFor(const OsmWay& w, std::initializer_list<const char*> keys) {
  for (const char* key : keys) {
    const Access a = ParseAccess(w.Find(key));
    if (a != Access::kUnset) return a;
  }
  return Access::kUnset;
}

/// Access bits a `barrier=*` node imposes on the arcs beside it; 0 when it
/// stops nobody. The gate family is passable unless its own access tags say
/// otherwise; bollards and their kin bar motor vehicles by default. Any other
/// barrier value (kerb, fence, toll_booth, ...) is ignored.
uint16_t BarrierAccessFlags(const OsmWay& node) {
  const std::string* barrier = node.Find("barrier");
  if (barrier == nullptr) return 0;
  const std::string& b = *barrier;
  const bool gate = b == "gate" || b == "lift_gate" || b == "swing_gate" || b == "sliding_gate";
  const bool motor_block = b == "bollard" || b == "block" || b == "chain" || b == "cycle_barrier";
  if (!gate && !motor_block) return 0;
  const Access bicycle = AccessFor(node, {"bicycle", "vehicle", "access"});
  const Access foot = AccessFor(node, {"foot", "access"});
  Access motor = AccessFor(node, {"motor_vehicle", "vehicle", "access"});
  if (motor_block && motor == Access::kUnset) motor = Access::kDenied;
  uint16_t flags = 0;
  if (bicycle == Access::kDenied) flags |= kArcNoBicycle;
  if (bicycle == Access::kPrivate) flags |= kArcPrivateBicycle;
  if (foot == Access::kDenied) flags |= kArcNoFoot;
  if (foot == Access::kPrivate) flags |= kArcPrivateFoot;
  if (motor == Access::kDenied) flags |= kArcNoMotorVehicle;
  if (motor == Access::kPrivate) flags |= kArcPrivateMotorVehicle;
  return flags;
}

/// The route network a `route=bicycle` relation's `network` tag names.
BikeRoute BikeRouteFromNetwork(const std::string* network) {
  if (network == nullptr) return BikeRoute::kLocal;
  if (*network == "ncn" || *network == "icn") return BikeRoute::kNational;
  if (*network == "rcn") return BikeRoute::kRegional;
  return BikeRoute::kLocal;
}

/// A way's signed bike routes, with and against its direction.
struct WayBikeRoutes {
  BikeRoute fwd = BikeRoute::kNone;
  BikeRoute bwd = BikeRoute::kNone;
};

// --- turn restrictions, as they come off the relation ----------------------

// A `type=restriction` relation after its tags are understood but before
// anything has been resolved onto the graph — pass 1 sees relations before
// there are any graph nodes to resolve them against.
struct PendingRestriction {
  int64_t from_way = 0;
  int64_t to_way = 0;
  int64_t via_node = 0;
  TurnRestrictionKind kind = TurnRestrictionKind::kNo;
};

// True when `except` excuses a car from this restriction. OSM writes it as a
// semicolon-separated mode list ("bicycle;psv"); only the modes that cover a
// private car matter here, since that is the only profile the router applies
// restrictions to.
bool ExceptsMotorCar(const std::string& except) {
  size_t i = 0;
  while (i < except.size()) {
    size_t j = except.find(';', i);
    if (j == std::string::npos) j = except.size();
    std::string mode = except.substr(i, j - i);
    // Trim: "bicycle; psv" is as common as the canonical form.
    size_t b = mode.find_first_not_of(" \t");
    size_t e = mode.find_last_not_of(" \t");
    if (b != std::string::npos) mode = mode.substr(b, e - b + 1);
    if (mode == "motorcar" || mode == "motor_vehicle" || mode == "vehicle") return true;
    i = j + 1;
  }
  return false;
}

/// The direction a way may be travelled, from `oneway`, `junction` and the
/// motorway implication. kBoth when `honor_oneway` is off.
EdgeDir ResolveDirection(const OsmWay& w, RoadClass klass, const RoadGraphBuildOptions& opts) {
  if (!opts.honor_oneway) return EdgeDir::kBoth;

  bool implied = klass == RoadClass::kMotorway || klass == RoadClass::kMotorwayLink;
  const std::string* junction = w.Find("junction");
  if (junction != nullptr && (*junction == "roundabout" || *junction == "circular")) {
    implied = true;
  }

  const std::string* oneway = w.Find("oneway");
  if (oneway == nullptr) return implied ? EdgeDir::kForward : EdgeDir::kBoth;
  if (IsTrue(*oneway)) return EdgeDir::kForward;
  // `oneway=-1` is deprecated upstream and still all over the planet file.
  if (*oneway == "-1" || *oneway == "reverse") return EdgeDir::kBackward;
  // An explicit `oneway=no` beats the motorway/roundabout implication.
  if (IsFalse(*oneway)) return EdgeDir::kBoth;
  return implied ? EdgeDir::kForward : EdgeDir::kBoth;
}

/// Why ReadWay kept or dropped a way.
enum class WayVerdict { kKept, kNotRoad, kDroppedAccess };

/// Reads everything the graph keeps from a way's own tags into `kept`: class,
/// access, speed, direction, lanes, surface and bike provision. The way's id,
/// refs and name are left to the caller. Anything but kKept leaves `kept` partial.
WayVerdict ReadWay(const OsmWay& w, const RoadGraphBuildOptions& opts, KeptWay* kept) {
  // `route=ferry` takes first refusal over `highway=*` (O5e). A few ferry
  // ways also carry a highway tag for the slipway at either end, and a way
  // that says it is a ferry line is a ferry line whatever else is on it.
  RoadClass klass = RoadClass::kNone;
  const std::string* route = w.Find("route");
  const bool is_ferry = opts.include_ferries && route != nullptr && *route == "ferry";
  if (is_ferry) {
    klass = RoadClass::kFerry;
  } else {
    const std::string* highway = w.Find("highway");
    if (highway == nullptr) return WayVerdict::kNotRoad;
    klass = RoadClassFromHighwayTag(*highway);
  }
  if (klass == RoadClass::kNone) return WayVerdict::kNotRoad;
  uint16_t access_flags = 0;
  if (opts.honor_access) {
    // `vehicle` is bicycle AND motor_vehicle in OSM's hierarchy, so it sits
    // between the two mode keys and the generic one for a bike, and is not
    // in foot's chain at all.
    const Access bicycle = AccessFor(w, {"bicycle", "vehicle", "access"});
    const Access foot = AccessFor(w, {"foot", "access"});
    const Access motor = AccessFor(w, {"motor_vehicle", "vehicle", "access"});
    if (bicycle == Access::kDenied) access_flags |= kArcNoBicycle;
    if (bicycle == Access::kPrivate) access_flags |= kArcPrivateBicycle;
    if (foot == Access::kDenied) access_flags |= kArcNoFoot;
    if (foot == Access::kPrivate) access_flags |= kArcPrivateFoot;
    if (motor == Access::kDenied) access_flags |= kArcNoMotorVehicle;
    if (motor == Access::kPrivate) access_flags |= kArcPrivateMotorVehicle;
    // Nobody at all may travel it: not worth a node. A way barred to only
    // SOME modes stays, carrying the bits above — that is what lets one
    // graph serve a driving, a walking and a bicycle query. Only an
    // outright `no` counts here: a bare `access=private` marks all three
    // modes private and this test does not fire, which is the whole of the
    // Kiawah fix — the way stays in the graph and costs more to use.
    const uint16_t kAllModes = kArcNoBicycle | kArcNoFoot | kArcNoMotorVehicle;
    if ((access_flags & kAllModes) == kAllModes) return WayVerdict::kDroppedAccess;
  }

  // A toll is not an access statement — everyone may use the road, it just
  // costs — so it is read whatever `honor_access` says. The mode-qualified
  // forms (`toll:hgv`, `toll:N3`) are lorry signage and are left alone.
  const std::string* toll = w.Find("toll");
  if (toll != nullptr && IsTrue(*toll)) access_flags |= kArcToll;
  if (const std::string* golf = w.Find("golf")) {
    if (*golf == "cartpath") access_flags |= kArcGolfCartpath;
    if (*golf == "path") access_flags |= kArcGolfPath;
  }
  const std::string* bicycle = w.Find("bicycle");
  if (bicycle != nullptr && *bicycle == "designated") access_flags |= kArcBicycleDesignated;
  const std::string* bridge = w.Find("bridge");
  const std::string* tunnel = w.Find("tunnel");
  if ((bridge != nullptr && *bridge != "no") || (tunnel != nullptr && *tunnel != "no"))
    access_flags |= kArcStructure;

  if (opts.cycle_only) {
    if (!IsCycleable(klass) || (access_flags & kArcNoBicycle) != 0) return WayVerdict::kNotRoad;
  }
  // cycle_only wins over the driving filter, the same way it does in the
  // router: a bike graph that then dropped every non-driveable class would
  // throw away the cycleways and paths it exists to hold.
  if (!opts.cycle_only && !opts.include_non_driveable && !IsDriveable(klass))
    return WayVerdict::kNotRoad;

  // A `highway=pedestrian` + `area=yes` is a plaza polygon, not a line to
  // travel along; routing across one needs a mesh nobody has built.
  const std::string* area = w.Find("area");
  if (area != nullptr && IsTrue(*area)) return WayVerdict::kNotRoad;

  kept->klass = klass;
  kept->access_flags = access_flags;

  int speed = 0;
  if (klass == RoadClass::kFerry) {
    // A boat has no speed limit posted on it. What the crossing takes is
    // `duration`, and a speed cannot be had from it until the geometry is
    // resolved and the line has a length — so the duration is carried and
    // the class default stands in until then.
    const std::string* duration = w.Find("duration");
    if (duration != nullptr) kept->duration_s = ParseDurationSeconds(*duration);
  } else {
    const std::string* maxspeed = w.Find("maxspeed");
    if (maxspeed != nullptr) speed = ParseMaxSpeedKph(*maxspeed);
    if (speed > 0) kept->access_flags |= kArcSpeedPosted;
  }
  if (speed == 0) speed = DefaultSpeedKph(klass);
  kept->speed_kph = static_cast<uint8_t>(speed);

  kept->dir = ResolveDirection(w, klass, opts);
  kept->lanes = ParseLanes(w.Find("lanes"));
  kept->surface = SurfaceFromValue(w.Find("surface"));
  // Right-hand traffic: the right side is ridden with the way, the left
  // against it. On a one-way street either side is ridden with the traffic,
  // unless the side is tagged as contraflow.
  const BikeProvision right = SideProvision(w, "right");
  const BikeProvision left = SideProvision(w, "left");
  if (kept->dir == EdgeDir::kBoth) {
    kept->bike_fwd = right;
    kept->bike_bwd = left;
  } else {
    auto with_traffic = [&](BikeProvision p, const char* side) {
      const std::string* o = w.Find(std::string("cycleway:") + side + ":oneway");
      return o != nullptr && *o == "-1" ? BikeProvision::kNone : p;
    };
    const BikeProvision best = std::max(with_traffic(right, "right"), with_traffic(left, "left"));
    (kept->dir == EdgeDir::kForward ? kept->bike_fwd : kept->bike_bwd) = best;
  }
  return WayVerdict::kKept;
}

/// The arc a kept way or built edge makes in its own direction, without
/// geometry, name, length or target.
template <class Way>
RoadArc ForwardArcOf(const Way& e) {
  RoadArc a;
  a.klass = e.klass;
  a.speed_kph = e.speed_kph;
  a.lanes = e.lanes;
  a.surface = e.surface;
  a.bike = e.bike_fwd;
  a.bike_route = e.route_fwd;
  a.flags = static_cast<uint16_t>((e.dir != EdgeDir::kBackward ? kArcForward : 0) |
                                  (e.dir != EdgeDir::kForward ? kArcBackward : 0) |
                                  e.access_flags);
  return a;
}

/// Pass 0, only with RoadGraphBuildOptions::clip: the IDs of the nodes inside
/// the clip box, unsorted.
class ClipPass : public OsmSink {
 public:
  ClipPass(const RoadGraphBuildOptions& opts, std::vector<int64_t>* inside)
      : opts_(opts), inside_(inside) {}

  bool WantWays() const override { return false; }
  bool Continue() const override { return !opts_.keep_going || opts_.keep_going(); }
  void Way(const OsmWay&) override {}

  void Node(int64_t id, double lat, double lon) override {
    const GeoRect& b = opts_.clip_box;
    if (lat >= b.ll.lat && lat <= b.ur.lat && lon >= b.ll.lon && lon <= b.ur.lon) {
      inside_->push_back(id);
    }
  }

 private:
  const RoadGraphBuildOptions& opts_;
  std::vector<int64_t>* inside_;
};

// Pass 1: ways and restriction relations. Collects the ways worth keeping and
// every node ID they touch (endpoints twice, so an endpoint always ends up a
// vertex). Relations come after ways in every OSM file, XML or PBF, so one
// pass sees both — and nothing here needs the ways to be resolved yet.
class WayPass : public OsmSink {
 public:
  WayPass(const RoadGraphBuildOptions& opts, std::vector<KeptWay>* ways,
          std::vector<int64_t>* ref_uses, std::vector<std::string>* names,
          std::unordered_map<std::string, uint32_t>* name_index,
          std::unordered_set<int64_t>* seen_way_ids,
          std::vector<PendingRestriction>* restrictions, BeachWays* beach,
          std::unordered_map<int64_t, WayBikeRoutes>* bike_routes,
          const std::vector<int64_t>* inside, RoadGraphBuildStats* stats)
      : opts_(opts), ways_(ways), ref_uses_(ref_uses), names_(names),
        name_index_(name_index), seen_way_ids_(seen_way_ids),
        restrictions_(restrictions), beach_(beach), bike_routes_(bike_routes),
        inside_(inside), stats_(stats) {}

  bool WantNodes() const override { return false; }
  bool Continue() const override { return !opts_.keep_going || opts_.keep_going(); }
  bool WantRelations() const override {
    return opts_.honor_turn_restrictions || opts_.beaches || opts_.bike_routes;
  }
  void Node(int64_t, double, double) override {}

  void Relation(const OsmRelation& r) override {
    const std::string* type = r.Find("type");
    if (type == nullptr) return;
    if (opts_.bike_routes && *type == "route") {
      const std::string* route = r.Find("route");
      if (route != nullptr && *route == "bicycle") CollectBikeRoute(r);
      return;
    }
    if (opts_.beaches && *type == "multipolygon") {
      const std::string* natural = r.Find("natural");
      if (natural != nullptr && *natural == "beach") ++stats_->beach_relations_skipped;
      return;
    }
    if (!opts_.honor_turn_restrictions || *type != "restriction") return;
    // `restriction:hgv` and friends are lorry-only signage and do not bind a
    // car; the plain key is the one this router honours.
    const std::string* value = r.Find("restriction");
    if (value == nullptr) return;
    ++stats_->restrictions_seen;

    PendingRestriction pending;
    if (value->compare(0, 3, "no_") == 0) {
      pending.kind = TurnRestrictionKind::kNo;
    } else if (value->compare(0, 5, "only_") == 0) {
      pending.kind = TurnRestrictionKind::kOnly;
    } else {
      return;  // not a turn restriction we understand
    }

    const std::string* except = r.Find("except");
    if (except != nullptr && ExceptsMotorCar(*except)) {
      ++stats_->restrictions_excepted;
      return;
    }

    bool via_is_way = false;
    bool have_from = false, have_to = false, have_via = false;
    for (const OsmMember& m : r.members) {
      if (m.role == "from" && m.type == OsmMemberType::kWay) {
        // A restriction with two `from` members is malformed; the first wins.
        if (!have_from) { pending.from_way = m.ref; have_from = true; }
      } else if (m.role == "to" && m.type == OsmMemberType::kWay) {
        if (!have_to) { pending.to_way = m.ref; have_to = true; }
      } else if (m.role == "via") {
        if (m.type == OsmMemberType::kWay) {
          via_is_way = true;
        } else if (m.type == OsmMemberType::kNode && !have_via) {
          pending.via_node = m.ref;
          have_via = true;
        }
      }
    }
    if (via_is_way) {
      // Recognised and deliberately not applied — see the note in the header.
      ++stats_->restrictions_via_way;
      return;
    }
    if (!have_from || !have_to || !have_via) {
      ++stats_->restrictions_unresolved;
      return;
    }
    // Nothing is added to ref_uses_ here on purpose. The via node is named by
    // both the from and the to way, so if either survives the filter above it
    // already has the two uses that make it a vertex — and if neither does,
    // forcing it to be one would split a road that nothing else splits, i.e.
    // the graph would change shape depending on whether restrictions were
    // read. Resolution below catches the case where the ways went away.
    restrictions_->push_back(pending);
  }

  void Way(const OsmWay& w) override {
    ++stats_->ways_seen;
    if (beach_ != nullptr) CollectBeach(w);
    KeptWay kept;
    const WayVerdict verdict = ReadWay(w, opts_, &kept);
    // Tags first: the clip test is a search per ref, and most ways are not roads.
    if (verdict == WayVerdict::kDroppedAccess && Touches(w.refs)) ++stats_->ways_dropped_access;
    if (verdict != WayVerdict::kKept) return;

    if (w.refs.size() < 2) return;
    if (!Touches(w.refs)) {
      ++stats_->ways_clipped;
      return;
    }

    // Adjacent extracts overlap: the API returns a way that crosses the bbox
    // in full, so the same way ID appears in two files. Taking it twice would
    // duplicate every edge AND promote its shape points to junctions (they
    // would be "used" twice), so the graph would silently change shape with
    // the number of inputs.
    if (seen_way_ids_ != nullptr && !seen_way_ids_->insert(w.id).second) return;

    kept.id = w.id;
    kept.refs = w.refs;
    kept.name = InternName(w);
    if (kept.klass == RoadClass::kFerry) {
      ++stats_->ways_ferry;
      if (kept.duration_s > 0) ++stats_->ferries_timed;
    }

    for (int64_t ref : w.refs) ref_uses_->push_back(ref);
    ref_uses_->push_back(w.refs.front());  // endpoints are always vertices
    ref_uses_->push_back(w.refs.back());

    ways_->push_back(std::move(kept));
    ++stats_->ways_kept;
  }

 private:
  /// True when there is no clip or some ref is inside the clip box.
  bool Touches(const std::vector<int64_t>& refs) const {
    if (inside_ == nullptr) return true;
    for (int64_t ref : refs) {
      if (std::binary_search(inside_->begin(), inside_->end(), ref)) return true;
    }
    return false;
  }

  // A `forward` member is signed only in the way's direction, `backward` only
  // against it. Relation members (super-routes) are skipped: their children
  // are routes in their own right. A relation seen twice in merged inputs
  // marks the same ways again, which changes nothing.
  void CollectBikeRoute(const OsmRelation& r) {
    ++stats_->bike_route_relations;
    const BikeRoute network = BikeRouteFromNetwork(r.Find("network"));
    for (const OsmMember& m : r.members) {
      if (m.type != OsmMemberType::kWay) continue;
      WayBikeRoutes& w = (*bike_routes_)[m.ref];
      if (m.role != "backward") w.fwd = std::max(w.fwd, network);
      if (m.role != "forward") w.bwd = std::max(w.bwd, network);
    }
  }

  void CollectBeach(const OsmWay& w) {
    const std::string* natural = w.Find("natural");
    if (natural == nullptr) return;
    const bool coast = *natural == "coastline" && w.refs.size() >= 2;
    const bool polygon = !coast && IsBeachPolygon(w);
    if (!coast && !polygon) return;
    if (!Touches(w.refs)) return;
    if (!beach_->seen.insert(w.id).second) return;
    if (coast) {
      beach_->coastlines.push_back(w.refs);
      ++stats_->coastline_ways;
    } else {
      beach_->polygons.push_back(BeachWays::Polygon{w.refs, InternName(w)});
      ++stats_->beach_polygons;
    }
  }

  uint32_t InternName(const OsmWay& w) const {
    const std::string* name = w.Find("name");
    if (name == nullptr) name = w.Find("ref");  // "I 26" beats nothing
    if (name == nullptr || name->empty()) return 0;
    auto it = name_index_->find(*name);
    if (it != name_index_->end()) return it->second;
    uint32_t idx = static_cast<uint32_t>(names_->size());
    names_->push_back(*name);
    name_index_->emplace(*name, idx);
    return idx;
  }

  const RoadGraphBuildOptions& opts_;
  std::vector<KeptWay>* ways_;
  std::vector<int64_t>* ref_uses_;
  std::vector<std::string>* names_;
  std::unordered_map<std::string, uint32_t>* name_index_;
  std::unordered_set<int64_t>* seen_way_ids_;
  std::vector<PendingRestriction>* restrictions_;
  BeachWays* beach_;
  std::unordered_map<int64_t, WayBikeRoutes>* bike_routes_;
  const std::vector<int64_t>* inside_;  // sorted; null without a clip
  RoadGraphBuildStats* stats_;
};

// Pass 2: nodes only. Resolves coordinates for the IDs pass 1 asked for and
// nothing else — this is the whole reason the build is two passes. With
// `barriers` set it also records the access a barrier node on a road imposes,
// and with `signals` set which nodes are traffic signals, both indexed like
// `needed`.
class NodePass : public OsmSink {
 public:
  NodePass(const RoadGraphBuildOptions& opts, const std::vector<int64_t>& needed,
           std::vector<int32_t>* coords, std::vector<uint16_t>* barriers,
           std::vector<uint8_t>* signals)
      : opts_(opts), needed_(needed), coords_(coords), barriers_(barriers), signals_(signals) {}

  bool WantWays() const override { return false; }
  bool Continue() const override { return !opts_.keep_going || opts_.keep_going(); }
  bool WantNodeTags() const override { return barriers_ != nullptr || signals_ != nullptr; }
  void Way(const OsmWay&) override {}

  void Node(int64_t id, double lat, double lon) override {
    const size_t i = IndexOf(id);
    if (i == kMissing) return;
    (*coords_)[2 * i] = static_cast<int32_t>(std::lround(lat * 1e7));
    (*coords_)[2 * i + 1] = static_cast<int32_t>(std::lround(lon * 1e7));
  }

  void NodeTags(int64_t id, const std::vector<OsmTag>& tags) override {
    bool barrier = false;
    for (const OsmTag& t : tags) barrier = barrier || t.key == "barrier";
    const bool signal = signals_ != nullptr && IsTrafficSignal(tags);
    if (!(barrier && barriers_ != nullptr) && !signal) return;
    const size_t i = IndexOf(id);
    if (i == kMissing) return;
    if (signal) (*signals_)[i] = 1;
    if (barrier && barriers_ != nullptr) {
      scratch_.tags = tags;
      (*barriers_)[i] = BarrierAccessFlags(scratch_);
    }
  }

 private:
  static constexpr size_t kMissing = static_cast<size_t>(-1);

  size_t IndexOf(int64_t id) const {
    auto it = std::lower_bound(needed_.begin(), needed_.end(), id);
    if (it == needed_.end() || *it != id) return kMissing;
    return static_cast<size_t>(it - needed_.begin());
  }

  const RoadGraphBuildOptions& opts_;
  const std::vector<int64_t>& needed_;
  std::vector<int32_t>* coords_;
  std::vector<uint16_t>* barriers_;
  std::vector<uint8_t>* signals_;
  OsmWay scratch_;  // AccessFor reads tags through an OsmWay
};

/// Adds the beach polygons' and coastlines' node ids to `needed` (sorted) so
/// pass 2 resolves them. They are not road vertices and not road refs.
void MergeBeachRefs(const BeachWays& beach, std::vector<int64_t>* needed,
                    std::vector<uint8_t>* is_vertex, std::vector<uint8_t>* road_ref) {
  std::vector<int64_t> extra;
  for (const BeachWays::Polygon& p : beach.polygons)
    extra.insert(extra.end(), p.refs.begin(), p.refs.end());
  for (const auto& c : beach.coastlines) extra.insert(extra.end(), c.begin(), c.end());
  std::sort(extra.begin(), extra.end());
  extra.erase(std::unique(extra.begin(), extra.end()), extra.end());

  std::vector<int64_t> ids;
  std::vector<uint8_t> vertex, road;
  ids.reserve(needed->size() + extra.size());
  size_t i = 0, j = 0;
  while (i < needed->size() || j < extra.size()) {
    if (j == extra.size() || (i < needed->size() && (*needed)[i] <= extra[j])) {
      if (j < extra.size() && (*needed)[i] == extra[j]) ++j;
      ids.push_back((*needed)[i]);
      vertex.push_back((*is_vertex)[i]);
      road.push_back((*road_ref)[i]);
      ++i;
    } else {
      ids.push_back(extra[j++]);
      vertex.push_back(0);
      road.push_back(0);
    }
  }
  needed->swap(ids);
  is_vertex->swap(vertex);
  road_ref->swap(road);
}

/// Resolves the beach ways against pass 2's coordinates. A ring keeps its
/// resolved points; a coastline is split wherever a node is missing.
void ResolveBeachWays(const BeachWays& beach, const std::function<size_t(int64_t)>& index_of,
                      const std::vector<int32_t>& coords, std::vector<beach::Ring>* rings,
                      std::vector<beach::Line>* lines) {
  auto point_of = [&](int64_t id, GeoPoint* out) {
    const size_t ni = index_of(id);
    if (ni == static_cast<size_t>(-1) || coords[2 * ni] == kNoCoord) return false;
    *out = GeoPoint{coords[2 * ni] * 1e-7, coords[2 * ni + 1] * 1e-7};
    return true;
  };
  for (const BeachWays::Polygon& poly : beach.polygons) {
    beach::Ring ring;
    ring.name = poly.name;
    GeoPoint p;
    for (int64_t id : poly.refs) {
      if (!point_of(id, &p)) continue;
      ring.ids.push_back(id);
      ring.pts.push_back(p);
    }
    if (ring.pts.size() < 4) continue;
    if (ring.ids.front() != ring.ids.back()) {
      ring.ids.push_back(ring.ids.front());
      ring.pts.push_back(ring.pts.front());
    }
    ring.box = GeoRect{{90.0, 180.0}, {-90.0, -180.0}};
    for (const GeoPoint& q : ring.pts) {
      ring.box.ll.lat = std::min(ring.box.ll.lat, q.lat);
      ring.box.ll.lon = std::min(ring.box.ll.lon, q.lon);
      ring.box.ur.lat = std::max(ring.box.ur.lat, q.lat);
      ring.box.ur.lon = std::max(ring.box.ur.lon, q.lon);
    }
    rings->push_back(std::move(ring));
  }
  for (const auto& refs : beach.coastlines) {
    beach::Line line;
    GeoPoint p;
    for (int64_t id : refs) {
      if (point_of(id, &p)) {
        line.ids.push_back(id);
        line.pts.push_back(p);
        continue;
      }
      if (line.pts.size() >= 2) lines->push_back(line);
      line = beach::Line{};
    }
    if (line.pts.size() >= 2) lines->push_back(std::move(line));
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// Class tables
// ---------------------------------------------------------------------------

const char* RoadClassName(RoadClass klass) {
  if (klass >= RoadClass::kCount) return "";
  return kClassInfo[static_cast<size_t>(klass)].tag;
}

RoadClass RoadClassFromHighwayTag(const std::string& value) {
  for (size_t i = 0; i < static_cast<size_t>(RoadClass::kCount); ++i) {
    // kFerry is deliberately not reachable from a highway tag: OSM has no
    // `highway=ferry`, and letting one through here would put a boat's speed
    // and access rules on whatever mistagged way carried it.
    const RoadClass klass = static_cast<RoadClass>(i);
    if (klass == RoadClass::kFerry || klass == RoadClass::kBeach ||
        klass == RoadClass::kBeachAccess) {
      continue;
    }
    if (value == kClassInfo[i].tag) return static_cast<RoadClass>(i);
  }
  // `road` is OSM's "class unsurveyed" placeholder; it is still a road.
  if (value == "road") return RoadClass::kUnclassified;
  return RoadClass::kNone;
}

RoadClass RoadClassFromName(const std::string& name) {
  if (name == "ferry") return RoadClass::kFerry;
  if (name == "beach") return RoadClass::kBeach;
  if (name == "beach_access") return RoadClass::kBeachAccess;
  return RoadClassFromHighwayTag(name);
}

bool ReadWayTags(const OsmWay& way, const RoadGraphBuildOptions& options, RoadArc* forward) {
  KeptWay kept;
  if (ReadWay(way, options, &kept) != WayVerdict::kKept) return false;
  if (forward != nullptr) *forward = ForwardArcOf(kept);
  return true;
}

RoadCrossing CrossingClassOf(RoadClass met) {
  return static_cast<RoadCrossing>(CrossingLevel(met, false));
}

bool IsDriveable(RoadClass klass) {
  if (klass >= RoadClass::kCount) return false;
  return kClassInfo[static_cast<size_t>(klass)].driveable;
}

bool IsCycleable(RoadClass klass) {
  switch (klass) {
    case RoadClass::kCycleway:
    case RoadClass::kPath:
    case RoadClass::kResidential:
    case RoadClass::kLivingStreet:
    case RoadClass::kTrack:
    case RoadClass::kUnclassified:  // OSM's minor public road, not "unknown"
    case RoadClass::kTertiary:
    case RoadClass::kSecondary:
    case RoadClass::kService:
      return true;
    // Walking the bike, slowly — the cost model prices these accordingly.
    case RoadClass::kFootway:
    case RoadClass::kPedestrian:
      return true;
    // Bicycles are carried on essentially every ferry that takes anything at
    // all; the ones that do not say so with `bicycle=no`, which is on the arc.
    case RoadClass::kFerry:
      return true;
    case RoadClass::kBeach:
    case RoadClass::kBeachAccess:
      return true;
    default:
      // Motorway/trunk/primary and every _link off them: no bikes. Steps too
      // — carrying a bike up a staircase is not a route anyone asked for.
      return false;
  }
}

int DefaultSpeedKph(RoadClass klass) {
  if (klass >= RoadClass::kCount) return 0;
  return kClassInfo[static_cast<size_t>(klass)].speed_kph;
}

double GreatCircleMeters(double lat1, double lon1, double lat2, double lon2) {
  const double phi1 = lat1 * kDegToRad;
  const double phi2 = lat2 * kDegToRad;
  const double dphi = (lat2 - lat1) * kDegToRad;
  const double dlam = (lon2 - lon1) * kDegToRad;
  const double s1 = std::sin(dphi * 0.5);
  const double s2 = std::sin(dlam * 0.5);
  double a = s1 * s1 + std::cos(phi1) * std::cos(phi2) * s2 * s2;
  if (a > 1.0) a = 1.0;
  return 2.0 * kEarthRadiusMeters * std::asin(std::sqrt(a));
}

// ---------------------------------------------------------------------------
// RoadGraph
// ---------------------------------------------------------------------------

void RoadGraph::Finalize() {
  if (names_.empty()) names_.push_back(std::string());
  if (arc_begin_.size() != nodes_.size() + 1) {
    // A hand-assembled graph that forgot the sentinel is a programming
    // error, not a data error; make it loud rather than reading past the end.
    arc_begin_.resize(nodes_.size() + 1, static_cast<uint32_t>(arcs_.size()));
  }

  BuildRestrictionIndex();

  bounds_ = GeoRect{};
  grid_cols_ = grid_rows_ = 0;
  grid_begin_.clear();
  grid_items_.clear();
  arc_ids_.clear();
  arc_bounds_ = GeoRect{};
  arc_cols_ = arc_rows_ = 0;
  arc_grid_begin_.clear();
  arc_grid_items_.clear();
  if (nodes_.empty()) return;

  int32_t min_lat = nodes_[0].lat_e7, max_lat = nodes_[0].lat_e7;
  int32_t min_lon = nodes_[0].lon_e7, max_lon = nodes_[0].lon_e7;
  for (const RoadNode& n : nodes_) {
    min_lat = std::min(min_lat, n.lat_e7);
    max_lat = std::max(max_lat, n.lat_e7);
    min_lon = std::min(min_lon, n.lon_e7);
    max_lon = std::max(max_lon, n.lon_e7);
  }
  bounds_.ll = GeoPoint{min_lat * 1e-7, min_lon * 1e-7};
  bounds_.ur = GeoPoint{max_lat * 1e-7, max_lon * 1e-7};

  // NOTE: an extract that straddles the antimeridian gets a bounds spanning
  // the world and a grid with useless cells. No public extract this port
  // ships does; a Fiji-shaped one would need the split-at-180 treatment the
  // catalog already has.
  const double target_per_cell = 64.0;
  int side = static_cast<int>(std::ceil(std::sqrt(nodes_.size() / target_per_cell)));
  if (side < 1) side = 1;
  if (side > 1024) side = 1024;
  grid_cols_ = grid_rows_ = side;
  grid_lat_step_ = (bounds_.ur.lat - bounds_.ll.lat) / grid_rows_;
  grid_lon_step_ = (bounds_.ur.lon - bounds_.ll.lon) / grid_cols_;
  if (grid_lat_step_ <= 0.0) grid_lat_step_ = 1e-9;
  if (grid_lon_step_ <= 0.0) grid_lon_step_ = 1e-9;

  const size_t cells = static_cast<size_t>(grid_cols_) * grid_rows_;
  std::vector<uint32_t> counts(cells + 1, 0);
  std::vector<uint32_t> cell_of(nodes_.size());
  for (size_t i = 0; i < nodes_.size(); ++i) {
    const GeoPoint p = location(static_cast<uint32_t>(i));
    int col = static_cast<int>((p.lon - bounds_.ll.lon) / grid_lon_step_);
    int row = static_cast<int>((p.lat - bounds_.ll.lat) / grid_lat_step_);
    col = std::min(std::max(col, 0), grid_cols_ - 1);
    row = std::min(std::max(row, 0), grid_rows_ - 1);
    uint32_t c = static_cast<uint32_t>(row) * grid_cols_ + col;
    cell_of[i] = c;
    ++counts[c + 1];
  }
  for (size_t c = 0; c < cells; ++c) counts[c + 1] += counts[c];
  grid_begin_ = counts;
  grid_items_.resize(nodes_.size());
  std::vector<uint32_t> fill = counts;
  for (size_t i = 0; i < nodes_.size(); ++i) {
    grid_items_[fill[cell_of[i]]++] = static_cast<uint32_t>(i);
  }

  BuildArcIndex();
}

void RoadGraph::BuildRestrictionIndex() {
  restriction_at_.clear();
  state_base_.clear();
  state_node_.clear();
  state_count_ = static_cast<uint32_t>(nodes_.size());

  // A restriction naming an arc or a node the graph does not have would be an
  // out-of-bounds read in the router's hot loop; drop it here, once, rather
  // than bounds-checking every relaxation.
  restrictions_.erase(
      std::remove_if(restrictions_.begin(), restrictions_.end(),
                     [this](const TurnRestriction& r) {
                       if (r.via_node >= nodes_.size()) return true;
                       const uint32_t lo = arc_begin_[r.via_node];
                       const uint32_t hi = arc_begin_[r.via_node + 1];
                       return r.from_arc < lo || r.from_arc >= hi || r.to_arc < lo ||
                              r.to_arc >= hi;
                     }),
      restrictions_.end());
  if (restrictions_.empty()) return;

  std::sort(restrictions_.begin(), restrictions_.end(),
            [](const TurnRestriction& a, const TurnRestriction& b) {
              if (a.via_node != b.via_node) return a.via_node < b.via_node;
              if (a.from_arc != b.from_arc) return a.from_arc < b.from_arc;
              return a.to_arc < b.to_arc;
            });

  for (size_t i = 0; i < restrictions_.size();) {
    size_t j = i;
    const uint32_t via = restrictions_[i].via_node;
    while (j < restrictions_.size() && restrictions_[j].via_node == via) ++j;
    restriction_at_.emplace(via, std::make_pair(static_cast<uint32_t>(i),
                                                static_cast<uint32_t>(j)));
    // One state per arc this node can be entered along, plus one for
    // "arrived along nothing" — the state a route that starts here is in.
    const uint32_t degree = arc_begin_[via + 1] - arc_begin_[via];
    state_base_.emplace(via, state_count_);
    for (uint32_t k = 0; k <= degree; ++k) state_node_.push_back(via);
    state_count_ += degree + 1;
    i = j;
  }
}

bool RoadGraph::TurnAllowed(uint32_t via, uint32_t from_arc, uint32_t to_arc) const {
  // Neither end of a route is a turn.
  if (from_arc == kNoArc || to_arc == kNoArc) return true;
  auto it = restriction_at_.find(via);
  if (it == restriction_at_.end()) return true;

  bool only_applies = false;
  for (uint32_t i = it->second.first; i < it->second.second; ++i) {
    const TurnRestriction& r = restrictions_[i];
    if (r.from_arc != from_arc) continue;
    if (r.kind == TurnRestrictionKind::kNo) {
      if (r.to_arc == to_arc) return false;
    } else {
      // `only_*` forbids every turn off this approach except the one named.
      // A second only_* off the same approach is contradictory data; taking
      // the union (any named turn passes) is the reading that never strands
      // a driver at a junction with no legal exit.
      if (r.to_arc == to_arc) return true;
      only_applies = true;
    }
  }
  return !only_applies;
}

uint32_t RoadGraph::ArcBetween(uint32_t from_node, uint32_t to_node) const {
  for (uint32_t a = arc_begin_[from_node]; a < arc_begin_[from_node + 1]; ++a) {
    if (arcs_[a].target == to_node) return a;
  }
  return kNoArc;
}

// The builder emits each road as a pair of arcs, one at each end, in edge
// order, so the k-th arc from u to w and the k-th arc from w to u are the same
// road. A closed loop stores both of its arcs at u, adjacent: forward, then
// reverse.
uint32_t RoadGraph::TwinArc(uint32_t from_node, uint32_t arc) const {
  if (from_node + 1 >= arc_begin_.size()) return kNoArc;
  if (arc < arc_begin_[from_node] || arc >= arc_begin_[from_node + 1]) return kNoArc;
  const uint32_t to_node = arcs_[arc].target;
  uint32_t rank = 0;
  for (uint32_t a = arc_begin_[from_node]; a < arc; ++a)
    if (arcs_[a].target == to_node) ++rank;
  if (to_node == from_node) rank ^= 1u;
  for (uint32_t a = arc_begin_[to_node]; a < arc_begin_[to_node + 1]; ++a) {
    if (arcs_[a].target != from_node) continue;
    if (rank == 0) return a;
    --rank;
  }
  return kNoArc;
}

bool RoadGraph::NearestNode(const GeoPoint& p, double max_meters, uint32_t* out_node,
                            double* out_meters, const NodeFilter& accept) const {
  if (nodes_.empty() || grid_cols_ == 0) return false;

  int col = static_cast<int>((p.lon - bounds_.ll.lon) / grid_lon_step_);
  int row = static_cast<int>((p.lat - bounds_.ll.lat) / grid_lat_step_);
  col = std::min(std::max(col, 0), grid_cols_ - 1);
  row = std::min(std::max(row, 0), grid_rows_ - 1);

  // Metres per cell, at this latitude, taking the smaller of the two axes:
  // a point in ring r+1 is at least r cells away, which is the stopping rule.
  const double lat_cell_m = grid_lat_step_ * kDegToRad * kEarthRadiusMeters;
  const double lon_cell_m =
      grid_lon_step_ * kDegToRad * kEarthRadiusMeters * std::cos(p.lat * kDegToRad);
  double cell_m = std::min(lat_cell_m, std::fabs(lon_cell_m));
  if (cell_m < 1e-6) cell_m = 1e-6;

  double best = std::numeric_limits<double>::infinity();
  uint32_t best_node = 0;
  const int max_ring = grid_cols_ + grid_rows_;
  for (int r = 0; r <= max_ring; ++r) {
    if (std::isfinite(best) && static_cast<double>(r - 1) * cell_m > best) break;
    if (static_cast<double>(r - 1) * cell_m > max_meters) break;

    bool any_cell = false;
    for (int dr = -r; dr <= r; ++dr) {
      for (int dc = -r; dc <= r; ++dc) {
        if (r > 0 && std::abs(dr) != r && std::abs(dc) != r) continue;  // ring only
        int rr = row + dr, cc = col + dc;
        if (rr < 0 || rr >= grid_rows_ || cc < 0 || cc >= grid_cols_) continue;
        any_cell = true;
        uint32_t c = static_cast<uint32_t>(rr) * grid_cols_ + cc;
        for (uint32_t k = grid_begin_[c]; k < grid_begin_[c + 1]; ++k) {
          const uint32_t n = grid_items_[k];
          // The filter is asked BEFORE the distance is kept, so a refused
          // node cannot win and cannot tighten the ring-stopping bound
          // either — the search has to keep widening past it to find the
          // nearest node this traveller can actually use.
          if (accept && !accept(n)) continue;
          const GeoPoint q = location(n);
          const double d = GreatCircleMeters(p.lat, p.lon, q.lat, q.lon);
          if (d < best) { best = d; best_node = n; }
        }
      }
    }
    if (!any_cell && r > 0 && std::isfinite(best)) break;
  }

  if (!std::isfinite(best) || best > max_meters) return false;
  if (out_node != nullptr) *out_node = best_node;
  if (out_meters != nullptr) *out_meters = best;
  return true;
}

void RoadGraph::NodesInRect(const GeoRect& rect,
                            const std::function<void(uint32_t)>& visit) const {
  if (nodes_.empty() || grid_cols_ == 0 || !visit) return;

  // A crossing rect becomes two boxes, so a node near +/-180 is visited once
  // and by exactly one of them. Everywhere else this is a one-element loop.
  for (const GeoRect& box : rect.SplitAtAntimeridian()) {
    // The cell range the box covers, clamped to the grid. floor() rather than
    // a cast because a box west or south of the graph gives a NEGATIVE index,
    // and truncation-towards-zero would turn -0.4 into cell 0 and quietly
    // widen the query to the graph's own edge.
    const double c0 = std::floor((box.ll.lon - bounds_.ll.lon) / grid_lon_step_);
    const double c1 = std::floor((box.ur.lon - bounds_.ll.lon) / grid_lon_step_);
    const double r0 = std::floor((box.ll.lat - bounds_.ll.lat) / grid_lat_step_);
    const double r1 = std::floor((box.ur.lat - bounds_.ll.lat) / grid_lat_step_);
    if (c1 < 0.0 || r1 < 0.0) continue;
    if (c0 > grid_cols_ - 1 || r0 > grid_rows_ - 1) continue;

    const int col_lo = std::max(0, static_cast<int>(c0));
    const int col_hi = std::min(grid_cols_ - 1, static_cast<int>(c1));
    const int row_lo = std::max(0, static_cast<int>(r0));
    const int row_hi = std::min(grid_rows_ - 1, static_cast<int>(r1));

    for (int rr = row_lo; rr <= row_hi; ++rr) {
      for (int cc = col_lo; cc <= col_hi; ++cc) {
        const uint32_t c = static_cast<uint32_t>(rr) * grid_cols_ + cc;
        for (uint32_t k = grid_begin_[c]; k < grid_begin_[c + 1]; ++k) {
          const uint32_t n = grid_items_[k];
          // The cells are a COARSE filter — a cell straddles the box edge —
          // so the box itself has the last word. `box` and not `rect`: the
          // split halves are the non-crossing ones, and Contains() on the
          // crossing original would accept a node the other half owns.
          if (box.Contains(location(n))) visit(n);
        }
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Point-to-segment snapping (§1d)
// ---------------------------------------------------------------------------

uint32_t RoadGraph::ArcSource(uint32_t arc_index) const {
  if (arc_index >= arcs_.size() || arc_begin_.size() < 2) return 0;
  // The last node whose range starts at or before this arc. arc_begin_ is
  // nondecreasing with repeats for degree-zero nodes, and upper_bound lands
  // past every repeat of the same value — which is the node that owns the arc,
  // since a node with no arcs owns none.
  auto it = std::upper_bound(arc_begin_.begin(), arc_begin_.end(), arc_index);
  return static_cast<uint32_t>((it - arc_begin_.begin()) - 1);
}

void RoadGraph::ArcShape(uint32_t arc_index, std::vector<GeoPoint>* out) const {
  if (out == nullptr || arc_index >= arcs_.size()) return;
  const RoadArc& a = arcs_[arc_index];
  out->reserve(out->size() + a.geom_count + 2);
  out->push_back(location(ArcSource(arc_index)));
  for (uint32_t k = 0; k < a.geom_count; ++k) out->push_back(arc_point(a, k));
  out->push_back(location(a.target));
}

void RoadGraph::BuildArcIndex() {
  arc_ids_.clear();
  arc_bounds_ = GeoRect{};
  arc_cols_ = arc_rows_ = 0;
  arc_grid_begin_.clear();
  arc_grid_items_.clear();
  if (arcs_.empty()) return;

  // --- which arcs -----------------------------------------------------------
  // One per undirected road. The mirrored arc stored at the other end is the
  // same tarmac and carries the same (mirrored) flags, so indexing both would
  // make every two-way street a pair of identical answers.
  for (uint32_t u = 0; u + 1 < arc_begin_.size(); ++u) {
    for (uint32_t ai = arc_begin_[u]; ai < arc_begin_[u + 1]; ++ai) {
      const RoadArc& a = arcs_[ai];
      if (a.target < u) continue;
      if (a.target == u) {
        // A closed way with no junction on it: both its arcs sit in this same
        // node's range, so keep the first and skip the twin.
        bool first = true;
        for (uint32_t bi = arc_begin_[u]; bi < ai; ++bi)
          if (arcs_[bi].target == u) first = false;
        if (!first) continue;
      }
      arc_ids_.push_back(ai);
    }
  }
  if (arc_ids_.empty()) return;

  // --- the box, over the SHAPE ---------------------------------------------
  int64_t segments = 0;
  bool first_point = true;
  std::vector<GeoPoint> shape;
  for (uint32_t k = 0; k < arc_ids_.size(); ++k) {
    shape.clear();
    ArcShape(arc_ids_[k], &shape);
    segments += static_cast<int64_t>(shape.size()) - 1;
    for (const GeoPoint& p : shape) {
      if (first_point) {
        arc_bounds_.ll = arc_bounds_.ur = p;
        first_point = false;
        continue;
      }
      arc_bounds_.ll.lat = std::min(arc_bounds_.ll.lat, p.lat);
      arc_bounds_.ll.lon = std::min(arc_bounds_.ll.lon, p.lon);
      arc_bounds_.ur.lat = std::max(arc_bounds_.ur.lat, p.lat);
      arc_bounds_.ur.lon = std::max(arc_bounds_.ur.lon, p.lon);
    }
  }
  if (segments <= 0) return;

  const double target_per_cell = 64.0;
  int side = static_cast<int>(std::ceil(std::sqrt(segments / target_per_cell)));
  if (side < 1) side = 1;
  if (side > 1024) side = 1024;
  arc_cols_ = arc_rows_ = side;
  arc_lat_step_ = (arc_bounds_.ur.lat - arc_bounds_.ll.lat) / arc_rows_;
  arc_lon_step_ = (arc_bounds_.ur.lon - arc_bounds_.ll.lon) / arc_cols_;
  if (arc_lat_step_ <= 0.0) arc_lat_step_ = 1e-9;
  if (arc_lon_step_ <= 0.0) arc_lon_step_ = 1e-9;

  auto col_of = [this](double lon) {
    int c = static_cast<int>(std::floor((lon - arc_bounds_.ll.lon) / arc_lon_step_));
    return std::min(std::max(c, 0), arc_cols_ - 1);
  };
  auto row_of = [this](double lat) {
    int r = static_cast<int>(std::floor((lat - arc_bounds_.ll.lat) / arc_lat_step_));
    return std::min(std::max(r, 0), arc_rows_ - 1);
  };

  // Each SEGMENT is registered in every cell its bounding box touches, and the
  // arc index goes in. A long diagonal therefore over-registers into cells it
  // only passes near, which costs a projection that comes out too far away and
  // is dropped — cheaper than a line rasteriser, and never wrong in the other
  // direction. That "never wrong" is what makes the ring sweep below sound: a
  // segment passing within d of the query has its closest point in a cell
  // within d, and its bounding box touches that cell.
  std::vector<std::pair<uint32_t, uint32_t>> pairs;
  pairs.reserve(static_cast<size_t>(segments));
  for (uint32_t k = 0; k < arc_ids_.size(); ++k) {
    shape.clear();
    ArcShape(arc_ids_[k], &shape);
    for (size_t g = 0; g + 1 < shape.size(); ++g) {
      const GeoPoint& a = shape[g];
      const GeoPoint& b = shape[g + 1];
      const int r0 = row_of(std::min(a.lat, b.lat));
      const int r1 = row_of(std::max(a.lat, b.lat));
      const int c0 = col_of(std::min(a.lon, b.lon));
      const int c1 = col_of(std::max(a.lon, b.lon));
      for (int r = r0; r <= r1; ++r)
        for (int c = c0; c <= c1; ++c)
          pairs.emplace_back(static_cast<uint32_t>(r) * arc_cols_ + c, k);
    }
  }
  std::sort(pairs.begin(), pairs.end());
  pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());

  const size_t cells = static_cast<size_t>(arc_cols_) * arc_rows_;
  arc_grid_begin_.assign(cells + 1, 0);
  for (const std::pair<uint32_t, uint32_t>& p : pairs) ++arc_grid_begin_[p.first + 1];
  for (size_t c = 0; c < cells; ++c) arc_grid_begin_[c + 1] += arc_grid_begin_[c];
  arc_grid_items_.resize(pairs.size());
  for (size_t i = 0; i < pairs.size(); ++i) arc_grid_items_[i] = pairs[i].second;
}

bool RoadGraph::NearestArcPoint(const GeoPoint& p, double max_meters, ArcSnap* out,
                                const ArcFilter& accept) const {
  if (arc_ids_.empty() || arc_cols_ == 0) return false;

  int col = static_cast<int>(std::floor((p.lon - arc_bounds_.ll.lon) / arc_lon_step_));
  int row = static_cast<int>(std::floor((p.lat - arc_bounds_.ll.lat) / arc_lat_step_));
  col = std::min(std::max(col, 0), arc_cols_ - 1);
  row = std::min(std::max(row, 0), arc_rows_ - 1);

  const double lat_cell_m = arc_lat_step_ * kDegToRad * kEarthRadiusMeters;
  const double lon_cell_m =
      arc_lon_step_ * kDegToRad * kEarthRadiusMeters * std::cos(p.lat * kDegToRad);
  double cell_m = std::min(lat_cell_m, std::fabs(lon_cell_m));
  if (cell_m < 1e-6) cell_m = 1e-6;

  ArcSnap best;
  double best_d = std::numeric_limits<double>::infinity();
  std::vector<GeoPoint> shape;
  std::vector<uint8_t> seen(arc_ids_.size(), 0);

  const int max_ring = arc_cols_ + arc_rows_;
  for (int r = 0; r <= max_ring; ++r) {
    if (std::isfinite(best_d) && static_cast<double>(r - 1) * cell_m > best_d) break;
    if (static_cast<double>(r - 1) * cell_m > max_meters) break;

    bool any_cell = false;
    for (int dr = -r; dr <= r; ++dr) {
      for (int dc = -r; dc <= r; ++dc) {
        if (r > 0 && std::abs(dr) != r && std::abs(dc) != r) continue;  // ring only
        const int rr = row + dr, cc = col + dc;
        if (rr < 0 || rr >= arc_rows_ || cc < 0 || cc >= arc_cols_) continue;
        any_cell = true;
        const uint32_t cell = static_cast<uint32_t>(rr) * arc_cols_ + cc;
        for (uint32_t i = arc_grid_begin_[cell]; i < arc_grid_begin_[cell + 1]; ++i) {
          const uint32_t k = arc_grid_items_[i];
          if (seen[k]) continue;  // a road spans cells; project it once
          seen[k] = 1;
          const uint32_t arc_index = arc_ids_[k];
          const RoadArc& a = arcs_[arc_index];
          // Asked BEFORE the distance is kept, so a refused road neither wins
          // nor tightens the ring bound — NearestNode's rule, same reason.
          if (accept && !accept(a)) continue;

          shape.clear();
          ArcShape(arc_index, &shape);
          if (shape.size() < 2) continue;

          double walked = 0.0;
          double this_d = std::numeric_limits<double>::infinity();
          double this_along = 0.0;
          GeoPoint this_point;
          for (size_t g = 0; g + 1 < shape.size(); ++g) {
            // The segment's length in the GRAPH's OWN metre. The projection
            // measures on a tangent plane through the QUERY, which is exact
            // where it matters (the perpendicular distance) and drifts over a
            // segment kilometres away — and `along_m / length_m` is the
            // fraction a router prices a partial arc by, so it has to be taken
            // against the same metre `RoadArc::length_m` was built in. Hence:
            // ProjectOntoSegment for the parameter, GreatCircleMeters for the
            // scale it is measured on.
            const double seg_m = GreatCircleMeters(shape[g].lat, shape[g].lon,
                                                  shape[g + 1].lat, shape[g + 1].lon);
            fv::SegmentProjection sp;
            if (fv::ProjectOntoSegment(p, shape[g], shape[g + 1], &sp)) {
              if (sp.distance_m < this_d) {
                const double t = sp.length_m > 0.0 ? sp.along_m / sp.length_m : 0.0;
                this_d = sp.distance_m;
                this_along = walked + t * seg_m;
                this_point = sp.point;
              }
            } else if (sp.distance_m < this_d) {
              // A degenerate segment (two identical shape points) has no
              // bearing, which is all ProjectOntoSegment refuses over; the
              // distance to the coincident point is still an answer.
              this_d = sp.distance_m;
              this_along = walked;
              this_point = shape[g];
            }
            walked += seg_m;
          }
          if (this_d >= best_d) continue;
          best_d = this_d;
          best.arc = arc_index;
          best.from = ArcSource(arc_index);
          best.to = a.target;
          best.point = this_point;
          best.distance_m = this_d;
          best.along_m = this_along;
          best.length_m = walked;
        }
      }
    }
    if (!any_cell && r > 0 && std::isfinite(best_d)) break;
  }

  if (!std::isfinite(best_d) || best_d > max_meters) return false;
  if (out != nullptr) *out = best;
  return true;
}

Status RoadGraph::Save(const std::string& path) const {
  std::string buf;
  buf.append(kMagic, sizeof(kMagic));
  PutU32(&buf, kFormatVersion);
  PutU32(&buf, has_elevation() ? kHasElevation : 0);
  PutU32(&buf, static_cast<uint32_t>(nodes_.size()));
  PutU32(&buf, static_cast<uint32_t>(arcs_.size()));
  PutU32(&buf, static_cast<uint32_t>(geometry_.size() / 2));
  PutU32(&buf, static_cast<uint32_t>(names_.size()));
  PutU32(&buf, static_cast<uint32_t>(restrictions_.size()));  // version 2 and up

  for (const RoadNode& n : nodes_) {
    PutI32(&buf, n.lat_e7);
    PutI32(&buf, n.lon_e7);
    PutI64(&buf, n.osm_id);
  }
  for (size_t i = 0; i <= nodes_.size(); ++i) {
    PutU32(&buf, i < arc_begin_.size() ? arc_begin_[i] : static_cast<uint32_t>(arcs_.size()));
  }
  for (const RoadArc& a : arcs_) {
    PutU32(&buf, a.target);
    PutU32(&buf, a.geom_begin);
    PutU32(&buf, a.geom_count);
    PutU32(&buf, a.name);
    PutF32(&buf, a.length_m);
    // klass | flags(low 8) | speed | flags(high 8). The top byte was spare
    // through O5, so the flag bits that landed in it are silently clear in an
    // older file — no version bump, and an O4/O5 graph still loads.
    PutU32(&buf, static_cast<uint32_t>(a.klass) |
                     (static_cast<uint32_t>(a.flags & 0xFF) << 8) |
                     (static_cast<uint32_t>(a.speed_kph) << 16) |
                     (static_cast<uint32_t>((a.flags >> 8) & 0xFF) << 24));
    PutU32(&buf, static_cast<uint32_t>(a.bike) | (static_cast<uint32_t>(a.lanes & 0x0F) << 3) |
                     (static_cast<uint32_t>(a.bike_route) << 7) |
                     (static_cast<uint32_t>(a.surface) << 9) |
                     (static_cast<uint32_t>(a.signal ? 1 : 0) << 11) |
                     (static_cast<uint32_t>(a.crossing) << 12) |
                     (static_cast<uint32_t>(a.crossing_from) << 14));
  }
  for (int32_t v : geometry_) PutI32(&buf, v);
  for (const std::string& s : names_) {
    PutU32(&buf, static_cast<uint32_t>(s.size()));
    buf.append(s);
  }
  for (const TurnRestriction& r : restrictions_) {
    PutU32(&buf, r.via_node);
    PutU32(&buf, r.from_arc);
    PutU32(&buf, r.to_arc);
    PutU32(&buf, static_cast<uint32_t>(r.kind));
  }
  if (has_elevation()) {
    for (const RoadArc& a : arcs_) PutU32(&buf, a.climb_dm | (static_cast<uint32_t>(a.descent_dm) << 16));
    for (int32_t e : node_elev_dm_) PutI32(&buf, e);
  }

  std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
  if (!out) return Status::Error(kIoError, "cannot write " + path);
  out.write(buf.data(), static_cast<std::streamsize>(buf.size()));
  if (!out) return Status::Error(kIoError, "short write on " + path);
  return Status::Ok();
}

Status RoadGraph::Load(const std::string& path, RoadGraph* out) {
  if (out == nullptr) return Status::Error(kInvalidArg, "RoadGraph::Load: null out");
  std::ifstream in(path.c_str(), std::ios::binary | std::ios::ate);
  if (!in) return Status::Error(kIoError, "cannot open " + path);
  const std::streamoff size = in.tellg();
  in.seekg(0);
  std::string buf(static_cast<size_t>(size), '\0');
  if (size > 0 && !in.read(&buf[0], size)) {
    return Status::Error(kIoError, "short read on " + path);
  }

  Cursor c(buf.data(), buf.size());
  char magic[8];
  if (!c.Bytes(magic, 8) || std::memcmp(magic, kMagic, 8) != 0) {
    return Status::Error(kInvalidArg, path + ": not an fvroad graph");
  }
  const uint32_t version = c.U32();
  if (version < 1 || version > kFormatVersion) {
    return Status::Error(kUnsupported, path + ": unsupported fvroad version");
  }
  const uint32_t file_flags = c.U32();  // reserved, and written as 0, before v4
  const uint32_t node_count = c.U32();
  const uint32_t arc_count = c.U32();
  const uint32_t geom_count = c.U32();
  const uint32_t name_count = c.U32();
  // Version 1 predates turn restrictions and has no count field at all.
  const uint32_t restriction_count = version >= 2 ? c.U32() : 0;
  if (!c.ok()) return Status::Error(kIoError, path + ": truncated header");

  // Reject a header whose counts cannot fit in the bytes that follow before
  // reserving gigabytes on their say-so.
  const uint64_t min_bytes = static_cast<uint64_t>(node_count) * 16 +
                             (static_cast<uint64_t>(node_count) + 1) * 4 +
                             static_cast<uint64_t>(arc_count) * (version >= 3 ? 28 : 24) +
                             static_cast<uint64_t>(geom_count) * 8 +
                             static_cast<uint64_t>(name_count) * 4 +
                             static_cast<uint64_t>(restriction_count) * 16;
  if (min_bytes > c.remaining()) {
    return Status::Error(kIoError, path + ": header counts exceed file size");
  }

  RoadGraph g;
  g.nodes_.resize(node_count);
  for (RoadNode& n : g.nodes_) {
    n.lat_e7 = c.I32();
    n.lon_e7 = c.I32();
    n.osm_id = c.I64();
  }
  g.arc_begin_.resize(static_cast<size_t>(node_count) + 1);
  for (uint32_t& v : g.arc_begin_) v = c.U32();
  g.arcs_.resize(arc_count);
  for (RoadArc& a : g.arcs_) {
    a.target = c.U32();
    a.geom_begin = c.U32();
    a.geom_count = c.U32();
    a.name = c.U32();
    a.length_m = c.F32();
    const uint32_t packed = c.U32();
    a.klass = static_cast<RoadClass>(packed & 0xFF);
    a.flags = static_cast<uint16_t>(((packed >> 8) & 0xFF) | (((packed >> 24) & 0xFF) << 8));
    a.speed_kph = static_cast<uint8_t>((packed >> 16) & 0xFF);
    if (version >= 3) {
      const uint32_t attrs = c.U32();
      a.bike = static_cast<BikeProvision>(std::min<uint32_t>(attrs & 0x07, 3));
      a.lanes = static_cast<uint8_t>((attrs >> 3) & 0x0F);
      a.bike_route = static_cast<BikeRoute>((attrs >> 7) & 0x03);
      a.surface = static_cast<RoadSurface>((attrs >> 9) & 0x03);
      a.signal = ((attrs >> 11) & 0x01) != 0;
      a.crossing = static_cast<RoadCrossing>((attrs >> 12) & 0x03);
      a.crossing_from = static_cast<RoadCrossing>((attrs >> 14) & 0x03);
    }
  }
  g.geometry_.resize(static_cast<size_t>(geom_count) * 2);
  for (int32_t& v : g.geometry_) v = c.I32();
  g.names_.resize(name_count);
  for (std::string& s : g.names_) {
    const uint32_t len = c.U32();
    if (!c.ok() || len > c.remaining()) {
      return Status::Error(kIoError, path + ": truncated name table");
    }
    s.resize(len);
    if (len > 0) c.Bytes(&s[0], len);
  }
  g.restrictions_.resize(restriction_count);
  for (TurnRestriction& r : g.restrictions_) {
    r.via_node = c.U32();
    r.from_arc = c.U32();
    r.to_arc = c.U32();
    r.kind = c.U32() == 1 ? TurnRestrictionKind::kOnly : TurnRestrictionKind::kNo;
  }
  if (file_flags & kHasElevation) {
    if (static_cast<uint64_t>(arc_count) * 4 + static_cast<uint64_t>(node_count) * 4 >
        c.remaining()) {
      return Status::Error(kIoError, path + ": truncated elevation");
    }
    for (RoadArc& a : g.arcs_) {
      const uint32_t v = c.U32();
      a.climb_dm = static_cast<uint16_t>(v & 0xFFFF);
      a.descent_dm = static_cast<uint16_t>(v >> 16);
    }
    g.node_elev_dm_.resize(node_count);
    for (int32_t& e : g.node_elev_dm_) e = c.I32();
  }
  if (!c.ok()) return Status::Error(kIoError, path + ": truncated graph");

  // Structural validation: a corrupt index here is an out-of-bounds read in
  // every hot loop of the router.
  for (size_t i = 0; i + 1 < g.arc_begin_.size(); ++i) {
    if (g.arc_begin_[i] > g.arc_begin_[i + 1] || g.arc_begin_[i + 1] > arc_count) {
      return Status::Error(kIoError, path + ": arc index is not monotonic");
    }
  }
  for (const RoadArc& a : g.arcs_) {
    if (a.target >= node_count) return Status::Error(kIoError, path + ": arc target out of range");
    if (static_cast<uint64_t>(a.geom_begin) + a.geom_count > geom_count) {
      return Status::Error(kIoError, path + ": arc geometry out of range");
    }
    if (a.name >= name_count) return Status::Error(kIoError, path + ": arc name out of range");
  }

  g.Finalize();
  *out = std::move(g);
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// Building
// ---------------------------------------------------------------------------

Status BuildRoadGraph(const std::vector<std::string>& inputs,
                      const RoadGraphBuildOptions& options, RoadGraph* out,
                      RoadGraphBuildStats* stats) {
  if (out == nullptr) return Status::Error(kInvalidArg, "BuildRoadGraph: null out");
  if (inputs.empty()) return Status::Error(kInvalidArg, "BuildRoadGraph: no inputs");

  RoadGraphBuildStats local;
  RoadGraphBuildStats& st = (stats != nullptr) ? *stats : local;
  st = RoadGraphBuildStats{};

  std::vector<KeptWay> ways;
  std::vector<int64_t> ref_uses;
  std::vector<std::string> names(1);  // names[0] == "" == "unnamed"
  std::unordered_map<std::string, uint32_t> name_index;

  auto stopped = [&options] { return options.keep_going && !options.keep_going(); };
  auto interrupted = [] { return Status::Error(kInterrupted, "BuildRoadGraph: cancelled"); };

  // --- pass 0: nodes inside the clip box ----------------------------------
  std::vector<int64_t> inside;
  if (options.clip) {
    ClipPass pass(options, &inside);
    for (const std::string& path : inputs) {
      Status s = ReadOsmFile(path, &pass);
      if (!s.ok()) return s;
    }
    if (stopped()) return interrupted();
    std::sort(inside.begin(), inside.end());
    inside.erase(std::unique(inside.begin(), inside.end()), inside.end());
    st.clip_nodes_inside = static_cast<int64_t>(inside.size());
  }

  // --- pass 1: ways -------------------------------------------------------
  // The de-duplication set is only worth its memory when more than one file
  // is being merged: a single OSM file cannot contain a way twice.
  std::unordered_set<int64_t> seen_way_ids;
  std::vector<PendingRestriction> pending_restrictions;
  BeachWays beach_ways;
  std::unordered_map<int64_t, WayBikeRoutes> bike_routes;
  {
    WayPass pass(options, &ways, &ref_uses, &names, &name_index,
                 inputs.size() > 1 ? &seen_way_ids : nullptr, &pending_restrictions,
                 options.beaches ? &beach_ways : nullptr, &bike_routes,
                 options.clip ? &inside : nullptr, &st);
    for (const std::string& path : inputs) {
      Status s = ReadOsmFile(path, &pass);
      if (!s.ok()) return s;
    }
  }
  std::vector<int64_t>().swap(inside);
  if (stopped()) return interrupted();
  // Relations follow the ways in the file, so routes are attached afterwards.
  if (!bike_routes.empty()) {
    for (KeptWay& w : ways) {
      auto it = bike_routes.find(w.id);
      if (it == bike_routes.end()) continue;
      w.route_fwd = it->second.fwd;
      w.route_bwd = it->second.bwd;
    }
  }
  std::unordered_map<int64_t, WayBikeRoutes>().swap(bike_routes);
  if (ways.empty()) {
    return Status::Error(kNotFound, "BuildRoadGraph: no routable highway ways in the input");
  }

  // A node ID used twice is a junction (or a way end, counted twice above).
  std::sort(ref_uses.begin(), ref_uses.end());
  std::vector<int64_t> needed;
  std::vector<uint8_t> is_vertex;
  needed.reserve(ref_uses.size() / 2);
  for (size_t i = 0; i < ref_uses.size();) {
    size_t j = i;
    while (j < ref_uses.size() && ref_uses[j] == ref_uses[i]) ++j;
    needed.push_back(ref_uses[i]);
    is_vertex.push_back((j - i) >= 2 ? 1 : 0);
    i = j;
  }
  std::vector<int64_t>().swap(ref_uses);
  std::vector<uint8_t> road_ref(needed.size(), 1);  // used by a kept road way
  if (options.beaches) MergeBeachRefs(beach_ways, &needed, &is_vertex, &road_ref);
  st.nodes_needed = static_cast<int64_t>(needed.size());

  // --- pass 2: nodes ------------------------------------------------------
  std::vector<int32_t> coords(needed.size() * 2, kNoCoord);
  std::vector<uint16_t> barrier_at;
  if (options.honor_access) barrier_at.assign(needed.size(), 0);
  std::vector<uint8_t> signal_at;
  if (options.traffic_signals) signal_at.assign(needed.size(), 0);
  {
    NodePass pass(options, needed, &coords, options.honor_access ? &barrier_at : nullptr,
                  options.traffic_signals ? &signal_at : nullptr);
    for (const std::string& path : inputs) {
      Status s = ReadOsmFile(path, &pass);
      if (!s.ok()) return s;
    }
  }
  if (stopped()) return interrupted();
  for (size_t i = 0; i < needed.size(); ++i) {
    if (coords[2 * i] != kNoCoord) ++st.nodes_resolved;
  }
  // A barrier splits its way so the arcs on either side of it can carry it.
  // Beach nodes are not road refs; a barrier on a dune fence stays off.
  for (size_t i = 0; i < barrier_at.size(); ++i) {
    if (barrier_at[i] == 0) continue;
    if (!road_ref[i]) {
      barrier_at[i] = 0;
      continue;
    }
    is_vertex[i] = 1;
    ++st.barrier_nodes;
  }

  auto index_of = [&needed](int64_t id) -> size_t {
    auto it = std::lower_bound(needed.begin(), needed.end(), id);
    if (it == needed.end() || *it != id) return static_cast<size_t>(-1);
    return static_cast<size_t>(it - needed.begin());
  };

  // A barrier where one way ends and another passes through guards the branch
  // (a gated driveway off a street), so only the ending ways take it. A
  // barrier inside a way, or where ways only end, applies to every side.
  enum : uint8_t { kBarrierEnds = 1, kBarrierPasses = 2 };
  std::vector<uint8_t> barrier_role;
  if (st.barrier_nodes > 0) {
    barrier_role.assign(needed.size(), 0);
    for (const KeptWay& w : ways) {
      for (size_t k = 0; k < w.refs.size(); ++k) {
        const size_t ni = index_of(w.refs[k]);
        if (ni == static_cast<size_t>(-1) || barrier_at[ni] == 0) continue;
        barrier_role[ni] |= (k == 0 || k + 1 == w.refs.size()) ? kBarrierEnds : kBarrierPasses;
      }
    }
    for (uint8_t role : barrier_role) {
      if (role == (kBarrierEnds | kBarrierPasses)) ++st.barrier_branches;
    }
  }

  // Beach geometry, and the road nodes that lead onto it. Those are promoted
  // to vertices here, before node numbering, so an access arc has a node to
  // start from.
  std::vector<beach::Ring> beach_rings;
  std::vector<beach::Line> beach_lines;
  std::unordered_map<size_t, uint16_t> access_at;  // needed index -> access flags
  if (options.beaches) {
    ResolveBeachWays(beach_ways, index_of, coords, &beach_rings, &beach_lines);
    std::unordered_set<int64_t> ring_ids;
    for (const beach::Ring& r : beach_rings) ring_ids.insert(r.ids.begin(), r.ids.end());
    for (const KeptWay& w : ways) {
      for (size_t k = 0; k < w.refs.size(); ++k) {
        const bool end = k == 0 || k + 1 == w.refs.size();
        if (!end && ring_ids.count(w.refs[k]) == 0) continue;
        const size_t ni = index_of(w.refs[k]);
        if (ni == static_cast<size_t>(-1) || coords[2 * ni] == kNoCoord) continue;
        const GeoPoint p{coords[2 * ni] * 1e-7, coords[2 * ni + 1] * 1e-7};
        if (ring_ids.count(w.refs[k]) == 0 &&
            !beach::NearAnyRing(beach_rings, p, options.beach_access_snap_m)) {
          continue;
        }
        // A node several ways reach is as open as the most open of them. Only
        // the access bits carry onto the sand: a golf path's end does not make
        // the dune crossing a golf path.
        const uint16_t access = w.access_flags & kAccessBits;
        auto it = access_at.find(ni);
        if (it == access_at.end()) {
          access_at.emplace(ni, access);
        } else {
          it->second &= access;
        }
        is_vertex[ni] = 1;
      }
    }
    // A coastline node a road also uses becomes a vertex, so the run passes
    // through the road's node rather than beside it.
    for (const beach::Line& line : beach_lines) {
      for (int64_t id : line.ids) {
        const size_t ni = index_of(id);
        if (ni != static_cast<size_t>(-1) && road_ref[ni]) is_vertex[ni] = 1;
      }
    }
  }

  // --- assign graph node indices to resolved vertices ---------------------
  std::vector<uint32_t> node_of(needed.size(), kNoIndex);
  RoadGraph g;
  std::vector<RoadNode>& gnodes = g.mutable_nodes();
  for (size_t i = 0; i < needed.size(); ++i) {
    if (!is_vertex[i] || coords[2 * i] == kNoCoord) continue;
    node_of[i] = static_cast<uint32_t>(gnodes.size());
    RoadNode n;
    n.lat_e7 = coords[2 * i];
    n.lon_e7 = coords[2 * i + 1];
    n.osm_id = needed[i];
    gnodes.push_back(n);
  }

  // A signal on a junction controls it; one on the approach controls the
  // junction within signal_reach_m of it (marked as edges are cut).
  std::vector<uint8_t> node_signal(gnodes.size(), 0);
  for (size_t i = 0; i < signal_at.size(); ++i) {
    if (!signal_at[i] || !road_ref[i]) continue;
    ++st.signal_nodes;
    if (node_of[i] != kNoIndex) node_signal[node_of[i]] = 1;
  }

  // --- cut each way into edges at its vertices ----------------------------
  std::vector<int32_t>& geom = g.mutable_geometry();
  std::vector<BuiltEdge> edges;
  std::vector<int32_t> pending;  // interior geometry of the edge in progress
  std::vector<size_t> pending_signals;  // interior points of it that are signals

  for (const KeptWay& w : ways) {
    size_t start = static_cast<size_t>(-1);
    pending.clear();
    // O5e: a ferry's speed is its crossing time over its own length, which is
    // only knowable here. The way's edges are rewritten once it is cut, at
    // one speed for all of them — the boat does not go faster in the middle.
    // On a clipped extract the length is short of the real crossing, so the
    // implied speed is low and the ferry merely looks less attractive; that
    // is the safe direction to be wrong in.
    const size_t way_edge_begin = edges.size();
    double way_length_m = 0.0;
    size_t first_ni = static_cast<size_t>(-1), last_ni = static_cast<size_t>(-1);
    if (!barrier_role.empty()) {
      first_ni = index_of(w.refs.front());
      last_ni = index_of(w.refs.back());
    }
    auto barrier_for = [&](size_t ni) -> uint16_t {
      if (barrier_role.empty() || barrier_at[ni] == 0) return 0;
      const bool branch = barrier_role[ni] == (kBarrierEnds | kBarrierPasses);
      if (branch && ni != first_ni && ni != last_ni) return 0;
      return barrier_at[ni];
    };
    for (int64_t ref : w.refs) {
      const size_t ni = index_of(ref);
      const bool resolved = ni != static_cast<size_t>(-1) && coords[2 * ni] != kNoCoord;
      if (!resolved) {
        // A clipped extract references nodes it does not contain. The edge in
        // progress runs off the map; drop it and restart past the gap.
        if (start != static_cast<size_t>(-1)) ++st.edges_dropped_unresolved;
        start = static_cast<size_t>(-1);
        pending.clear();
        pending_signals.clear();
        continue;
      }
      if (start == static_cast<size_t>(-1)) {
        if (node_of[ni] != kNoIndex) start = ni;
        continue;
      }
      if (node_of[ni] == kNoIndex) {  // interior shape point
        if (!signal_at.empty() && signal_at[ni]) pending_signals.push_back(pending.size() / 2);
        pending.push_back(coords[2 * ni]);
        pending.push_back(coords[2 * ni + 1]);
        continue;
      }

      if (ni != start) {  // a zero-length self loop is not an edge
        BuiltEdge e;
        e.way_id = w.id;
        e.u = node_of[start];
        e.v = node_of[ni];
        e.geom_begin = static_cast<uint32_t>(geom.size() / 2);
        e.geom_count = static_cast<uint32_t>(pending.size() / 2);
        e.name = w.name;
        e.klass = w.klass;
        e.speed_kph = w.speed_kph;
        e.dir = w.dir;
        e.access_flags = w.access_flags;
        e.bike_fwd = w.bike_fwd;
        e.bike_bwd = w.bike_bwd;
        e.lanes = w.lanes;
        e.route_fwd = w.route_fwd;
        e.route_bwd = w.route_bwd;
        e.surface = w.surface;
        const uint16_t barred = barrier_for(start) | barrier_for(ni);
        if (barred != 0) ++st.edges_at_barrier;
        e.access_flags |= barred;

        double len = 0.0;
        double plat = coords[2 * start] * 1e-7, plon = coords[2 * start + 1] * 1e-7;
        std::vector<double> signal_m;  // distance from u of each interior signal
        size_t next_signal = 0;
        for (size_t k = 0; k < pending.size(); k += 2) {
          const double qlat = pending[k] * 1e-7, qlon = pending[k + 1] * 1e-7;
          len += GreatCircleMeters(plat, plon, qlat, qlon);
          plat = qlat;
          plon = qlon;
          if (next_signal < pending_signals.size() && pending_signals[next_signal] == k / 2) {
            signal_m.push_back(len);
            ++next_signal;
          }
        }
        len += GreatCircleMeters(plat, plon, coords[2 * ni] * 1e-7, coords[2 * ni + 1] * 1e-7);
        e.length_m = static_cast<float>(len);
        for (double d : signal_m) {
          if (d <= options.signal_reach_m) node_signal[e.u] = 1;
          if (len - d <= options.signal_reach_m) node_signal[e.v] = 1;
        }
        way_length_m += len;

        geom.insert(geom.end(), pending.begin(), pending.end());
        edges.push_back(e);
        ++st.edges;
      }
      start = ni;
      pending.clear();
      pending_signals.clear();
    }

    if (w.duration_s > 0 && way_length_m > 0.0) {
      const double kph = (way_length_m / 1000.0) / (w.duration_s / 3600.0);
      // Clamped into the byte the speed is stored in. A crossing so slow it
      // rounds to zero would divide by 1 km/h in travel_seconds(), so the
      // floor is 1 — slow, but finite and monotone in the duration.
      const int rounded = static_cast<int>(kph + 0.5);
      const uint8_t speed = static_cast<uint8_t>(rounded < 1 ? 1 : (rounded > 255 ? 255 : rounded));
      for (size_t i = way_edge_begin; i < edges.size(); ++i) edges[i].speed_kph = speed;
    }
  }

  if (options.beaches) {
    std::vector<beach::AccessCandidate> candidates;
    for (const auto& a : access_at) {
      if (node_of[a.first] == kNoIndex) continue;
      candidates.push_back(beach::AccessCandidate{
          node_of[a.first],
          GeoPoint{coords[2 * a.first] * 1e-7, coords[2 * a.first + 1] * 1e-7}, a.second});
    }
    // access_at is unordered; the graph must not depend on hash order.
    std::sort(candidates.begin(), candidates.end(),
              [](const beach::AccessCandidate& a, const beach::AccessCandidate& b) {
                return a.node < b.node;
              });

    uint32_t beach_name = 0;
    auto found = name_index.find("Beach");
    if (found != name_index.end()) {
      beach_name = found->second;
    } else {
      beach_name = static_cast<uint32_t>(names.size());
      names.push_back("Beach");
      name_index.emplace("Beach", beach_name);
    }

    beach::Params params;
    params.line_snap_m = options.beach_line_snap_m;
    params.gap_m = options.beach_gap_m;
    params.access_snap_m = options.beach_access_snap_m;
    params.access_max_m = options.beach_access_max_m;
    beach::Result synth;
    beach::Synthesize(
        beach_rings, beach_lines, candidates,
        [&](int64_t id) -> uint32_t {
          const size_t ni = index_of(id);
          return ni == static_cast<size_t>(-1) ? kNoArc : node_of[ni];
        },
        static_cast<uint32_t>(gnodes.size()), beach_name, params, &synth);

    for (const beach::NewNode& n : synth.nodes) {
      RoadNode rn;
      rn.lat_e7 = static_cast<int32_t>(std::lround(n.p.lat * 1e7));
      rn.lon_e7 = static_cast<int32_t>(std::lround(n.p.lon * 1e7));
      rn.osm_id = n.osm_id;
      gnodes.push_back(rn);
    }
    for (const beach::NewEdge& ne : synth.edges) {
      BuiltEdge e;
      e.u = ne.u;
      e.v = ne.v;
      e.geom_begin = static_cast<uint32_t>(geom.size() / 2);
      e.geom_count = static_cast<uint32_t>(ne.interior.size());
      for (const GeoPoint& p : ne.interior) {
        geom.push_back(static_cast<int32_t>(std::lround(p.lat * 1e7)));
        geom.push_back(static_cast<int32_t>(std::lround(p.lon * 1e7)));
      }
      e.name = ne.name;
      e.length_m = static_cast<float>(ne.length_m);
      e.klass = ne.klass;
      e.speed_kph = static_cast<uint8_t>(DefaultSpeedKph(ne.klass));
      e.access_flags = ne.access_flags;
      edges.push_back(e);
      ++st.edges;
    }
    st.beach_runs = synth.runs;
    st.beach_run_m = synth.run_m;
    st.beach_access_arcs = synth.access_arcs;
    st.beach_access_unreached = synth.access_unreached;
  }

  // --- CSR ----------------------------------------------------------------
  std::vector<uint32_t>& begin = g.mutable_arc_begin();
  begin.assign(gnodes.size() + 1, 0);
  for (const BuiltEdge& e : edges) {
    ++begin[e.u + 1];
    ++begin[e.v + 1];
  }
  for (size_t i = 1; i < begin.size(); ++i) begin[i] += begin[i - 1];

  std::vector<RoadArc>& arcs = g.mutable_arcs();
  arcs.resize(edges.size() * 2);
  // Which OSM way each arc came from. Build-time only: a restriction names
  // ways, the graph knows arcs, and this is the join between them. It is not
  // persisted — nothing after resolution asks the question again.
  std::vector<int64_t> arc_way(arcs.size(), 0);
  std::vector<uint32_t> fill(begin.begin(), begin.end());
  for (const BuiltEdge& e : edges) {
    RoadArc fwd = ForwardArcOf(e);
    fwd.geom_begin = e.geom_begin;
    fwd.geom_count = e.geom_count;
    fwd.name = e.name;
    fwd.length_m = e.length_m;
    fwd.target = e.v;
    arc_way[fill[e.u]] = e.way_id;
    arcs[fill[e.u]++] = fwd;

    RoadArc rev = fwd;
    rev.target = e.u;
    rev.bike = e.bike_bwd;
    rev.bike_route = e.route_bwd;
    // Mirrored: from v, "forward" means v -> u, which is the way's backward.
    // Access is a property of the road, not of a direction, so it is not.
    rev.flags = static_cast<uint16_t>((e.dir != EdgeDir::kForward ? kArcForward : 0) |
                                      (e.dir != EdgeDir::kBackward ? kArcBackward : 0) |
                                      kArcGeomReversed | e.access_flags);
    arc_way[fill[e.v]] = e.way_id;
    arcs[fill[e.v]++] = rev;
  }

  // --- signals and crossings at each arc's target -------------------------
  if (options.traffic_signals) {
    node_signal.resize(gnodes.size(), 0);
    for (uint8_t s : node_signal) st.signalled_junctions += s;
    // The busiest road met at `v` other than along `twin` (the arc back the
    // way the rider came), counting links as nothing.
    auto met_at = [&](uint32_t v, uint32_t twin) {
      uint8_t level = 0;
      for (uint32_t b = begin[v]; b < begin[v + 1]; ++b) {
        if (b != twin) level = std::max(level, CrossingLevel(arcs[b].klass, false));
      }
      return level;
    };
    for (uint32_t u = 0; u + 1 < begin.size(); ++u) {
      for (uint32_t a = begin[u]; a < begin[u + 1]; ++a) {
        RoadArc& arc = arcs[a];
        const uint32_t v = arc.target;
        // A short arc between two parts of one junction (a dual carriageway's
        // median, a signal mapped on each approach) is not a second stop.
        const bool inside = arc.length_m < options.signal_reach_m;
        if (node_signal[v]) {
          arc.signal = !(inside && node_signal[u]);
          continue;
        }
        const uint8_t own = CrossingLevel(arc.klass, true);
        const uint8_t met = met_at(v, g.TwinArc(u, a));
        if (met <= own) continue;
        if (inside && met_at(u, a) >= met) continue;
        arc.crossing = static_cast<RoadCrossing>(met);
      }
    }
    for (uint32_t u = 0; u + 1 < begin.size(); ++u) {
      for (uint32_t a = begin[u]; a < begin[u + 1]; ++a) {
        const uint32_t twin = g.TwinArc(u, a);
        if (twin != kNoArc) arcs[a].crossing_from = arcs[twin].crossing;
      }
    }
  }

  // --- resolve turn restrictions onto arcs --------------------------------
  // A restriction says (from way, via node, to way). What the router needs is
  // two arcs OF THE VIA NODE: the one running back along the from way (which
  // is exactly the identity of "how I arrived") and the one taking the to
  // way. Both are found by scanning the via node's own adjacency.
  if (!pending_restrictions.empty()) {
    std::vector<TurnRestriction>& out_restrictions = g.mutable_restrictions();
    std::vector<uint32_t> from_arcs, to_arcs;
    for (const PendingRestriction& p : pending_restrictions) {
      const size_t vi = index_of(p.via_node);
      if (vi == static_cast<size_t>(-1) || node_of[vi] == kNoIndex) {
        ++st.restrictions_unresolved;
        continue;
      }
      const uint32_t v = node_of[vi];

      from_arcs.clear();
      to_arcs.clear();
      for (uint32_t a = begin[v]; a < begin[v + 1]; ++a) {
        if (arc_way[a] == p.from_way) from_arcs.push_back(a);
        if (arc_way[a] == p.to_way) to_arcs.push_back(a);
      }
      if (from_arcs.empty() || to_arcs.empty()) {
        // One of the named ways is not a routable highway, was filtered out
        // by access, or runs off the edge of a clipped extract.
        ++st.restrictions_unresolved;
        continue;
      }

      // A way that only touches the via node contributes one arc; a way that
      // runs THROUGH it contributes two, and the relation does not say which
      // side the sign is on. Taking every pair applies the restriction to
      // both approaches: for a `no_*` that is the safe reading (it can forbid
      // a turn that was legal, never allow one that was not), for an `only_*`
      // it constrains an approach the mapper may not have meant. OSM's own
      // guidance is that the from way ends at the via node; a way that does
      // not is already ambiguous data.
      const bool u_turn = p.from_way == p.to_way;
      for (uint32_t fa : from_arcs) {
        for (uint32_t ta : to_arcs) {
          // from == to is a U-turn at the via node. When the relation names
          // the same way twice that IS the restriction; when it names two
          // different ways, a pair that came out equal is a resolution
          // artifact of a way meeting the node twice, not the sign.
          if (u_turn != (fa == ta)) continue;
          TurnRestriction r;
          r.via_node = v;
          r.from_arc = fa;
          r.to_arc = ta;
          r.kind = p.kind;
          out_restrictions.push_back(r);
          ++st.restrictions_applied;
        }
      }
    }
  }

  g.mutable_names() = std::move(names);
  g.Finalize();

  // Per-mode arc counts, over the finished graph. Counted here rather than as
  // the ways go by because what a caller wants to know is what the ROUTER
  // will see, and a way becomes two arcs per segment.
  for (const RoadArc& a : g.mutable_arcs()) {
    if (!a.motor_vehicle_allowed()) ++st.arcs_no_motor_vehicle;
    if (!a.bicycle_allowed()) ++st.arcs_no_bicycle;
    if (!a.foot_allowed()) ++st.arcs_no_foot;
    if (a.motor_vehicle_private()) ++st.arcs_private_motor_vehicle;
    if (a.bicycle_private()) ++st.arcs_private_bicycle;
    if (a.foot_private()) ++st.arcs_private_foot;
    if (a.is_ferry()) ++st.arcs_ferry;
    if (a.tolled()) ++st.arcs_toll;
    if (a.bike == BikeProvision::kSharedLane) ++st.arcs_bike_shared_lane;
    if (a.bike == BikeProvision::kLane) ++st.arcs_bike_lane;
    if (a.bike == BikeProvision::kTrack) ++st.arcs_bike_track;
    if (a.speed_posted()) ++st.arcs_speed_posted;
    if (a.bike_route == BikeRoute::kLocal) ++st.arcs_bike_route_local;
    if (a.bike_route == BikeRoute::kRegional) ++st.arcs_bike_route_regional;
    if (a.bike_route == BikeRoute::kNational) ++st.arcs_bike_route_national;
    if (a.signal) ++st.arcs_signal;
    if (a.crossing == RoadCrossing::kSecondary) ++st.arcs_crossing_secondary;
    if (a.crossing == RoadCrossing::kPrimary) ++st.arcs_crossing_primary;
    if (a.crossing == RoadCrossing::kTrunk) ++st.arcs_crossing_trunk;
    if (a.surface == RoadSurface::kPaved) ++st.arcs_surface_paved;
    if (a.surface == RoadSurface::kCompacted) ++st.arcs_surface_compacted;
    if (a.surface == RoadSurface::kRough) ++st.arcs_surface_rough;
  }

  *out = std::move(g);
  return Status::Ok();
}

}  // namespace routing
}  // namespace fv
