// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// fv_road_graph.h — the routable road graph (O4).
//
// Built offline from a raw OSM extract (see BuildRoadGraph) and saved as a
// compact `.fvroad` file; loaded at runtime by the router. The graph is
// *noded*: a vertex exists only where two or more ways share a node, or at a
// way's ends. Everything between two vertices is edge geometry, kept so a
// route can be drawn as the road actually runs rather than as a chord.
//
// Each undirected edge appears as two arcs, one in each endpoint's adjacency
// list. Both arcs carry the same pair of permissions, mirrored:
//
//   arc stored at u, target v:
//     kArcForward  -> driving u -> v is allowed
//     kArcBackward -> driving v -> u is allowed
//
// so a backward (reverse) search standing at v reads v's own arc list and
// tests kArcBackward. One CSR serves both directions of a bidirectional
// search; there is no separate reverse index.
//
// Coordinates are stored as degrees x 1e7 in int32 — OSM's own precision
// (~1 cm), exact, and half the size of a double.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "fvkit/geo.h"

namespace fv {
namespace routing {

// "no arc" / "no arrival" — used for a restriction that does not resolve and
// for the search state at a route's own start, which arrived along nothing.
constexpr uint32_t kNoArc = 0xFFFFFFFFu;

// ---------------------------------------------------------------------------
// Road classes
// ---------------------------------------------------------------------------

// The `highway=*` values worth routing on. Ordering is by descending
// importance and is part of the file format — append, never renumber.
enum class RoadClass : uint8_t {
  kMotorway = 0,
  kMotorwayLink,
  kTrunk,
  kTrunkLink,
  kPrimary,
  kPrimaryLink,
  kSecondary,
  kSecondaryLink,
  kTertiary,
  kTertiaryLink,
  kUnclassified,
  kResidential,
  kLivingStreet,
  kService,
  kTrack,
  kPedestrian,
  kFootway,
  kPath,
  kCycleway,
  kSteps,
  // O5e. Not a `highway=*` value at all — a ferry way is `route=ferry`, and
  // it is a class rather than a flag on a road because everything a class
  // decides differs on a boat: what may board it, how fast it goes (the
  // crossing's own `duration`, never the profile's walking speed) and whether
  // a route may use it. Appended, so a .fvroad written before it exists holds
  // no arc of this class and reads exactly as it always did.
  kFerry,
  /// Firm sand along the water's edge, synthesised from `natural=coastline`
  /// where it borders a beach polygon (RoadGraphBuildOptions::beaches).
  kBeach,
  /// Dry sand between a path end and the water's edge.
  kBeachAccess,
  kCount,
  kNone = 255,  // not a routable highway value
};

// The OSM tag value this class came from ("motorway_link", ...); "" for kNone.
const char* RoadClassName(RoadClass klass);

// Maps a `highway=*` tag value to a class, or kNone when the value is not
// something anything can travel along (bus_stop, crossing, proposed, ...).
// Never returns kFerry, kBeach or kBeachAccess: none is a `highway=*` value,
// and a caller naming a class by its own name wants RoadClassFromName below.
RoadClass RoadClassFromHighwayTag(const std::string& value);

// Maps a class's own name to the class — RoadClassFromHighwayTag plus the
// classes that do not come from a `highway=*` tag. This is what a rule file's
// `classes` object is resolved through, so a profile can weight "ferry".
RoadClass RoadClassFromName(const std::string& name);

// True for classes a car may use. Footways, paths, steps, cycleways and
// pedestrian streets are kept in the graph (a walking profile wants them)
// but excluded from a driving route. A ferry counts as driveable: whether a
// car may actually board is the way's own `motor_vehicle` access tag, which
// is on the arc.
bool IsDriveable(RoadClass klass);

bool IsCycleable(RoadClass klass);

// Fallback speed when the way carries no usable `maxspeed`, km/h.
int DefaultSpeedKph(RoadClass klass);

// ---------------------------------------------------------------------------
// Graph
// ---------------------------------------------------------------------------

enum ArcFlags : uint16_t {
  kArcForward = 1 << 0,   // source -> target permitted
  kArcBackward = 1 << 1,  // target -> source permitted
  kArcGeomReversed = 1 << 2,  // stored geometry runs target -> source
  // What OSM's access tags say about each mode, resolved at build time (see
  // AccessFor). Recorded per arc rather than only filtered at build time so
  // one general graph can answer a driving, walking AND bicycle query — and
  // so a .fvroad written before these bits existed reads them clear, i.e.
  // "nothing said", exactly the old behaviour.
  //
  // Two kinds of "you may not", because OSM means two different things by
  // them (O5b): `no` is a denial and the mode simply cannot use the arc,
  // while `private` is *permission the router does not hold* — the road is
  // there, it connects, and someone routing to a house behind the gate has to
  // be allowed down it. So `private` is a separate bit that prices the arc up
  // (RouteOptions::private_penalty) instead of removing it. Conflating the
  // two deleted 51 ways / 340 driveable arcs on Kiawah Island — most of the
  // island's streets — and left driving with no connected network at all.
  kArcNoBicycle = 1 << 3,
  kArcNoFoot = 1 << 4,
  kArcNoMotorVehicle = 1 << 5,
  kArcPrivateBicycle = 1 << 6,
  kArcPrivateFoot = 1 << 7,
  kArcPrivateMotorVehicle = 1 << 8,
  // `toll=yes` (O5e). A property of an ordinary road rather than a class of
  // its own, which is exactly why it is a bit: a tolled motorway is still a
  // motorway and keeps a motorway's weight. `toll:hgv` and the other
  // mode-qualified forms are lorry signage and are not read.
  kArcToll = 1 << 9,
  /// `golf=cartpath` and `golf=path`: a golf course's cart path, and the
  /// golfers' footpath between holes. Descriptive, not access: a profile's
  /// `golf_cartpath_penalty` and `golf_path_penalty` decide what they cost,
  /// and a graph written before they existed reads them clear.
  kArcGolfCartpath = 1 << 10,
  kArcGolfPath = 1 << 11,
  /// `bicycle=designated`: a positive statement that bikes belong here, which
  /// exempts a golf path from its profile penalty.
  kArcBicycleDesignated = 1 << 12,
  /// The speed came from a posted `maxspeed`, not the class default.
  kArcSpeedPosted = 1 << 13,
  /// `bridge=*` or `tunnel=*` other than `no`: the DEM under the arc is not
  /// the road, so its elevation is interpolated between its end nodes.
  kArcStructure = 1 << 14,
};

/// On-road bike provision for one direction of travel, weakest to strongest.
/// A side mapped as its own way (`cycleway:right=separate`) is kNone here; the
/// separate way is a kCycleway arc of its own.
enum class BikeProvision : uint8_t {
  kNone = 0,
  kSharedLane,  // `shared_lane`: sharrows, no space of its own
  kLane,        // `lane`, `buffered_lane`, `share_busway`
  kTrack,       // `track`: physically separated from traffic
};

/// The strongest signed bicycle route (`route=bicycle` relation) an arc
/// belongs to in its direction of travel, by the relation's `network`.
enum class BikeRoute : uint8_t {
  kNone = 0,
  kLocal,     // `lcn`, or no network tag
  kRegional,  // `rcn`
  kNational,  // `ncn`, `icn`
};

/// A way's `surface`, by how it rides. 0 when untagged or unrecognised.
enum class RoadSurface : uint8_t {
  kUnknown = 0,
  kPaved,      // asphalt, concrete, paving stones, wood
  kCompacted,  // compacted, fine gravel, sett and cobblestone
  kRough,      // gravel, dirt, ground, grass, sand and other unpaved
};

/// The busiest road a minor road meets at a junction without a traffic signal,
/// when that road is busier than the minor road's own class.
enum class RoadCrossing : uint8_t {
  kNone = 0,
  kSecondary,
  kPrimary,
  kTrunk,
};

struct RoadArc {
  uint32_t target = 0;
  uint32_t geom_begin = 0;  // index into RoadGraph::geometry
  uint32_t geom_count = 0;  // interior points only; endpoints come from nodes
  uint32_t name = 0;        // index into the name table; 0 = unnamed
  float length_m = 0.0f;
  RoadClass klass = RoadClass::kNone;
  // 16 bits since O5b. The on-disk word packs klass, flags and speed and had
  // its top byte spare, so the extra bits went there: a file written before
  // them reads them clear, i.e. "nothing said" — the same read-old-as-silent
  // rule the access bits themselves got.
  uint16_t flags = 0;
  uint8_t speed_kph = 0;
  /// Bike provision in this arc's direction of travel. Stored in the v3
  /// attribute word; a v1/v2 file reads kNone.
  BikeProvision bike = BikeProvision::kNone;
  /// The way's `lanes`, both directions, capped at 15; 0 when untagged.
  uint8_t lanes = 0;
  /// Signed bike route in this arc's direction. Bits 7-8 of the v3 attribute
  /// word, which earlier v3 files wrote as zero.
  BikeRoute bike_route = BikeRoute::kNone;
  /// The way's surface. Bits 9-10 of the v3 attribute word.
  RoadSurface surface = RoadSurface::kUnknown;
  /// The arc ends at a junction with a traffic signal. Bit 11.
  bool signal = false;
  /// The unsignalled busier road the arc meets at its target. Bits 12-13.
  RoadCrossing crossing = RoadCrossing::kNone;
  /// The unsignalled busier road at its source: its twin's `crossing`.
  /// Bits 14-15.
  RoadCrossing crossing_from = RoadCrossing::kNone;
  /// Metres climbed and descended in this arc's direction of travel, in
  /// decimetres; zero when the graph has no elevation (see AddElevation).
  uint16_t climb_dm = 0;
  uint16_t descent_dm = 0;

  bool forward() const { return (flags & kArcForward) != 0; }
  bool backward() const { return (flags & kArcBackward) != 0; }
  bool bicycle_allowed() const { return (flags & kArcNoBicycle) == 0; }
  bool foot_allowed() const { return (flags & kArcNoFoot) == 0; }
  bool motor_vehicle_allowed() const { return (flags & kArcNoMotorVehicle) == 0; }
  bool bicycle_private() const { return (flags & kArcPrivateBicycle) != 0; }
  bool foot_private() const { return (flags & kArcPrivateFoot) != 0; }
  bool motor_vehicle_private() const { return (flags & kArcPrivateMotorVehicle) != 0; }
  bool tolled() const { return (flags & kArcToll) != 0; }
  bool is_ferry() const { return klass == RoadClass::kFerry; }
  bool golf_cartpath() const { return (flags & kArcGolfCartpath) != 0; }
  bool golf_path() const { return (flags & kArcGolfPath) != 0; }
  bool bicycle_designated() const { return (flags & kArcBicycleDesignated) != 0; }
  bool speed_posted() const { return (flags & kArcSpeedPosted) != 0; }
  bool structure() const { return (flags & kArcStructure) != 0; }
  double climb_m() const { return climb_dm * 0.1; }
  double descent_m() const { return descent_dm * 0.1; }
  /// Either beach class: the run along the water or a crossing onto it.
  bool is_beach() const {
    return klass == RoadClass::kBeach || klass == RoadClass::kBeachAccess;
  }

  // Seconds to drive this arc at its posted/assumed speed.
  double travel_seconds() const {
    const double kph = speed_kph > 0 ? static_cast<double>(speed_kph) : 1.0;
    return length_m / (kph * (1000.0 / 3600.0));
  }
};

struct RoadNode {
  int32_t lat_e7 = 0;
  int32_t lon_e7 = 0;
  int64_t osm_id = 0;
};

// ---------------------------------------------------------------------------
// Turn restrictions (O5)
// ---------------------------------------------------------------------------

// A `type=restriction` relation, resolved onto the graph. OSM states one as
// (from way, via node, to way); by the time it is here both ways have become
// *arcs of the via node* — the arc leaving the via node back along the from
// way, and the arc leaving it along the to way. That is the shape the search
// needs: standing at the via node, "which way did I come in" and "which way
// am I about to leave" are both arcs in this node's own adjacency range.
//
// NOTE: `via way` restrictions (the ones whose via member is a way, not a
// node — a few per cent of the planet, mostly divided-highway U-turns) are
// counted by the builder and NOT applied. Applying one needs more history
// than "the arc I arrived on", which is all a search state carries here.
enum class TurnRestrictionKind : uint8_t {
  kNo = 0,    // no_left_turn, no_u_turn, ... — this turn is forbidden
  kOnly = 1,  // only_straight_on, ... — every OTHER turn is forbidden
};

struct TurnRestriction {
  uint32_t via_node = 0;
  uint32_t from_arc = 0;  // arc of via_node running back along the from way
  uint32_t to_arc = 0;    // arc of via_node the restricted turn would take
  TurnRestrictionKind kind = TurnRestrictionKind::kNo;
};

class RoadGraph {
 public:
  RoadGraph() = default;

  // --- topology ---------------------------------------------------------
  uint32_t node_count() const { return static_cast<uint32_t>(nodes_.size()); }
  uint32_t arc_count() const { return static_cast<uint32_t>(arcs_.size()); }
  uint32_t geometry_count() const { return static_cast<uint32_t>(geometry_.size()) / 2; }

  const RoadNode& node(uint32_t i) const { return nodes_[i]; }
  GeoPoint location(uint32_t i) const {
    return GeoPoint{nodes_[i].lat_e7 * 1e-7, nodes_[i].lon_e7 * 1e-7};
  }

  uint32_t arc_begin(uint32_t node) const { return arc_begin_[node]; }
  uint32_t arc_end(uint32_t node) const { return arc_begin_[node + 1]; }
  const RoadArc& arc(uint32_t i) const { return arcs_[i]; }

  // Interior geometry point `k` of arc `a`, in the arc's own direction of
  // travel (so walking a path's arcs concatenates without reversing).
  GeoPoint arc_point(const RoadArc& a, uint32_t k) const {
    const uint32_t idx = (a.flags & kArcGeomReversed) ? (a.geom_count - 1 - k) : k;
    const size_t base = 2 * (a.geom_begin + idx);
    return GeoPoint{geometry_[base] * 1e-7, geometry_[base + 1] * 1e-7};
  }

  const std::string& name(uint32_t idx) const { return names_[idx]; }
  // How many entries the name table has, index 0 (the empty name) included.
  // Public because the table is the cheap way to answer "which roads are
  // called X": it holds each distinct name ONCE, where the arcs hold it as
  // many times as the way was split, so a text search matches the table
  // first and then looks up an integer per arc.
  uint32_t name_count() const { return static_cast<uint32_t>(names_.size()); }

  GeoRect bounds() const { return bounds_; }

  // --- turn restrictions ------------------------------------------------
  uint32_t restriction_count() const { return static_cast<uint32_t>(restrictions_.size()); }
  const TurnRestriction& restriction(uint32_t i) const { return restrictions_[i]; }
  bool has_restrictions() const { return !restrictions_.empty(); }

  // True when this node is the via node of at least one restriction, i.e. the
  // one kind of node where a search has to remember how it arrived.
  bool node_restricted(uint32_t node) const {
    return restriction_at_.find(node) != restriction_at_.end();
  }

  // May a vehicle standing at `via`, having arrived along `from_arc`, leave
  // along `to_arc`? Both are arcs in via's own adjacency range. kNoArc for
  // either (the route starts or ends here) is always allowed — a restriction
  // constrains a turn, and neither end of a route is one.
  bool TurnAllowed(uint32_t via, uint32_t from_arc, uint32_t to_arc) const;

  // The arc of `from_node` whose target is `to_node`, or kNoArc. Linear in
  // the node's degree. With parallel edges between the same pair this returns
  // the first; use TwinArc when the arc travelled is known.
  uint32_t ArcBetween(uint32_t from_node, uint32_t to_node) const;

  /// The same road seen from its other end: the arc of `arc`'s target that
  /// runs back to `from_node`, the node `arc` is stored at. Exact where two
  /// nodes are joined by more than one road. kNoArc if `arc` is not one of
  /// `from_node`'s arcs. Linear in the two nodes' degrees.
  uint32_t TwinArc(uint32_t from_node, uint32_t arc) const;

  // --- search state space -----------------------------------------------
  // A plain Dijkstra label per node cannot express a turn restriction: the
  // cheapest way to reach the via node may be exactly the approach the sign
  // forbids, and the second-cheapest is the one that gets through. So a
  // restricted node is SPLIT — one state per arc it can be entered along,
  // plus one for "arrived along nothing" (a route's own start or end).
  // Every other node stays a single state whose id is the node id, which is
  // why a graph with no restrictions costs exactly what it did before O5.
  uint32_t state_count() const { return state_count_; }

  // First state id belonging to `node`'s split states, or kNoArc when the
  // node is not split (its only state is the node id itself).
  uint32_t state_base(uint32_t node) const {
    auto it = state_base_.find(node);
    return it == state_base_.end() ? kNoArc : it->second;
  }

  uint32_t node_of_state(uint32_t state) const {
    return state < nodes_.size() ? state : state_node_[state - nodes_.size()];
  }

  // --- lookup -----------------------------------------------------------
  // A node the caller is willing to snap to. The graph knows nothing about
  // profiles — that is the router's business — so the question "may this
  // traveller actually leave from here" arrives as a predicate rather than as
  // a mode this class would have to learn. Empty means "any node".
  using NodeFilter = std::function<bool(uint32_t)>;

  // Nearest graph node to `p` within `max_meters`, skipping any node `accept`
  // refuses. Uses a uniform grid built at load; returns false when nothing in
  // range is acceptable.
  //
  // WHY THE FILTER EXISTS. Graph nodes are junctions and endpoints only —
  // shape points are edge geometry — so the nearest node to a point can be
  // some way off, and it is chosen on distance alone. On Kiawah that put the
  // start of a bicycle route on a golf cart path 138 m away tagged
  // `bicycle=no`, while the cycleway 26 m away went unseen because its nearby
  // points are shape points; the router then reported the two ends as "not
  // connected", which is true of the nodes it picked and false of the map.
  // Distance is the wrong sole criterion when the nearest thing is one this
  // traveller may not use.
  bool NearestNode(const GeoPoint& p, double max_meters, uint32_t* out_node,
                   double* out_meters = nullptr,
                   const NodeFilter& accept = NodeFilter()) const;

  // --- point-to-segment snapping (§1d) ---------------------------------
  //
  // WHY THERE IS A SECOND ANSWER TO "WHERE IS THE NEAREST ROAD".
  // `NearestNode` indexes VERTICES, and a vertex exists only where ways meet
  // or a way ends — everything between is edge geometry. So the nearest node
  // to somebody standing in the middle of a long block is a junction that may
  // be hundreds of metres away, and a profile-aware filter (2026-08-27) only
  // makes it the nearest *usable* junction, not the nearest road. That is the
  // defect §1d names: a rider standing ON a cycleway was still attached to a
  // junction a hundred metres off it. This projects onto the SEGMENTS instead,
  // over a second grid built at Finalize time.

  // Where a point lands on the road shape.
  struct ArcSnap {
    uint32_t arc = kNoArc;    // index into the arc table
    uint32_t from = 0;        // the node whose adjacency holds `arc`
    uint32_t to = 0;          // arc(arc).target
    GeoPoint point;           // the query projected onto the road
    double distance_m = 0.0;  // query -> point
    // Both measured along the arc's OWN direction of travel (`from` -> `to`)
    // and in the graph's own metre, so `along_m / length_m` is the fraction of
    // the arc a router may price a partial traversal by. `length_m` is the
    // SHAPE length walked here, which is what that fraction has to be taken
    // against; `RoadArc::length_m` is the same number stored as a float.
    double along_m = 0.0;
    double length_m = 0.0;

    // The fraction of the arc at `point`, 0 at `from` and 1 at `to`.
    double t() const { return length_m > 0.0 ? along_m / length_m : 0.0; }

    // True when the projection landed on one of the arc's own endpoints, i.e.
    // when this snap says nothing a NearestNode snap would not have said.
    //
    // WITH A TOLERANCE, and it is load-bearing rather than defensive. The
    // graph stores degrees x 1e7 and reads them back as `e7 * 1e-7`, which
    // lands an ulp or so off the decimal literal a caller typed — so a query
    // that IS a junction projects a picometre along the road leaving it, and
    // without this every such call would produce a mid-arc anchor with a
    // zero-length first step. 1 cm is the precision the coordinates are stored
    // at, so anything inside it is the same place by the file's own account.
    static constexpr double kEndEpsilonMeters = 0.01;
    bool at_node() const {
      return along_m <= kEndEpsilonMeters || along_m >= length_m - kEndEpsilonMeters;
    }

    // The endpoint `point` is nearer to. Only meaningful when at_node().
    uint32_t nearest_end() const { return along_m <= length_m - along_m ? from : to; }
  };

  // An arc the caller is willing to snap to. Same shape and same reason as
  // NodeFilter: the graph knows nothing about profiles, so "may this traveller
  // use this road" arrives as a predicate. Empty means "any arc".
  using ArcFilter = std::function<bool(const RoadArc&)>;

  // The closest point on any acceptable road within `max_meters`. Returns
  // false when nothing in range is acceptable — like NearestNode, the filter
  // is asked BEFORE the distance is kept, so a refused road neither wins nor
  // tightens the ring-stopping bound.
  //
  // ONE CANDIDATE PER ROAD, not per arc: an undirected edge is two mirrored
  // arcs and only the one stored at the lower-numbered end is indexed. The
  // arc reported therefore may be either direction's; its flags carry both, so
  // a caller asking "may I drive from here toward `to`" reads `forward()` and
  // "toward `from`" reads `backward()`, exactly as it would anywhere else.
  bool NearestArcPoint(const GeoPoint& p, double max_meters, ArcSnap* out,
                       const ArcFilter& accept = ArcFilter()) const;

  // The node whose adjacency range contains `arc_index`. Binary search over
  // arc_begin_, because an arc index alone does not say where it is stored and
  // anything holding one (a snap, a route step) needs the other end.
  uint32_t ArcSource(uint32_t arc_index) const;

  // The arc's full shape, `from` and `to` included, in its own direction of
  // travel. Appends nothing when the arc index is out of range.
  void ArcShape(uint32_t arc_index, std::vector<GeoPoint>* out) const;

  // Every node inside `rect`, handed to `visit` one at a time.
  //
  // WHY IT IS HERE rather than a caller iterating node_count(). A debug view
  // of the network draws what is ON SCREEN, and on a continent-sized extract
  // the nodes on screen are a millionth of the nodes there are — so the
  // question "which nodes are in this box" has to be answered by the index
  // and not by a scan, or panning costs a full pass per frame. The grid
  // NearestNode already built answers it exactly, which is the whole reason
  // this is four lines rather than a second index.
  //
  // A crossing rect is split at the antimeridian and visited as two boxes, so
  // a node is never reported twice. Order is grid order — cell by cell, not
  // sorted, and not stable across a rebuild.
  void NodesInRect(const GeoRect& rect,
                   const std::function<void(uint32_t)>& visit) const;

  // --- elevation --------------------------------------------------------
  /// True when AddElevation has run (or the file carried elevation): every
  /// node has an elevation and every arc its climb and descent.
  bool has_elevation() const { return !node_elev_dm_.empty(); }
  /// Ground elevation of `node` in metres; 0 when the graph has none.
  double node_elevation_m(uint32_t node) const {
    return node_elev_dm_.empty() ? 0.0 : node_elev_dm_[node] * 0.1;
  }

  // --- persistence ------------------------------------------------------
  Status Save(const std::string& path) const;
  static Status Load(const std::string& path, RoadGraph* out);

  // Rebuilds the derived bounds and grid index. Called by Load and by the
  // builder; public so a hand-assembled graph (tests) can finish itself.
  void Finalize();

  // --- assembly (builder / tests) ---------------------------------------
  std::vector<RoadNode>& mutable_nodes() { return nodes_; }
  std::vector<uint32_t>& mutable_arc_begin() { return arc_begin_; }
  std::vector<RoadArc>& mutable_arcs() { return arcs_; }
  std::vector<int32_t>& mutable_geometry() { return geometry_; }
  std::vector<std::string>& mutable_names() { return names_; }
  std::vector<TurnRestriction>& mutable_restrictions() { return restrictions_; }
  /// One entry per node in decimetres, or empty for a graph without elevation.
  std::vector<int32_t>& mutable_node_elevation_dm() { return node_elev_dm_; }

 private:
  // Drops restrictions that name an arc this graph does not have, sorts what
  // is left and derives the lookup index and the split-state numbering.
  void BuildRestrictionIndex();

  // The arc-geometry grid NearestArcPoint sweeps.
  void BuildArcIndex();

  std::vector<RoadNode> nodes_;
  std::vector<uint32_t> arc_begin_;  // node_count + 1 entries
  std::vector<RoadArc> arcs_;
  std::vector<int32_t> geometry_;    // lat,lon interleaved, degrees x 1e7
  std::vector<std::string> names_;   // names_[0] is always ""
  std::vector<int32_t> node_elev_dm_;  // empty, or one per node

  // Sorted by (via_node, from_arc) in Finalize; restriction_at_ maps a via
  // node to its half-open range. A hash map rather than a per-node array
  // because restricted nodes are a fraction of a percent of any extract and
  // a node_count-sized index would cost more than the restrictions do.
  std::vector<TurnRestriction> restrictions_;
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> restriction_at_;

  std::unordered_map<uint32_t, uint32_t> state_base_;  // split node -> first state
  std::vector<uint32_t> state_node_;  // state - node_count -> node
  uint32_t state_count_ = 0;

  GeoRect bounds_;

  // Uniform grid over `bounds_`, cell lists in CSR form.
  int grid_cols_ = 0;
  int grid_rows_ = 0;
  double grid_lat_step_ = 0.0;
  double grid_lon_step_ = 0.0;
  std::vector<uint32_t> grid_begin_;
  std::vector<uint32_t> grid_items_;

  // The second grid, over arc GEOMETRY (see NearestArcPoint). It has its own
  // bounds and not `bounds_`: that box is the box of the VERTICES, and a
  // road's shape points can lie well outside their own endpoints' box — a
  // dogleg, a bay, a hairpin, and in the degenerate case of one east-west road
  // a node box with no height at all. Sizing the index off it would put the
  // shape in a cell the query for the same point never sweeps.
  //
  // COST: one entry per (segment bounding box cell), for one arc of each
  // undirected road, built at Finalize. That is the same limit the router's
  // per-query scratch already has (ledger 2b) — right for an island, a county
  // or a state, and a continent would want a windowed index instead.
  std::vector<uint32_t> arc_ids_;      // one arc index per undirected road
  GeoRect arc_bounds_;
  int arc_cols_ = 0;
  int arc_rows_ = 0;
  double arc_lat_step_ = 0.0;
  double arc_lon_step_ = 0.0;
  std::vector<uint32_t> arc_grid_begin_;
  std::vector<uint32_t> arc_grid_items_;  // indices into arc_ids_
};

// Great-circle distance in metres on a sphere of the WGS-84 mean radius.
// The graph is built and queried with the same function, so edge lengths and
// the A* heuristic can never disagree about what a metre is.
double GreatCircleMeters(double lat1, double lon1, double lat2, double lon2);

// ---------------------------------------------------------------------------
// Building
// ---------------------------------------------------------------------------

struct RoadGraphBuildOptions {
  // Keep foot/path/cycle classes in the graph. They cost little and a walking
  // profile is meaningless without them; a driving route ignores them.
  bool include_non_driveable = true;

  bool cycle_only = false;  // keep only cycleable classes (for a bike profile)

  // Admit `route=ferry` ways as arcs of RoadClass::kFerry (O5e). On, because
  // a ferry is often the only link between two halves of a coastal network
  // and a graph without it is disconnected where the real road system is not.
  // Off reproduces the pre-O5e graph exactly, which is what lets a test show
  // that a ferry is what changed an answer.
  bool include_ferries = true;

  // Honour `oneway`, `junction=roundabout` and the motorway implication.
  // Off makes every edge bidirectional — useful for diagnosing a graph, not
  // for producing a legal route.
  bool honor_oneway = true;

  // Read the access tags at all. On, a way barred to every mode is dropped
  // and one barred to some carries the bits; `private` is never a drop (see
  // ArcFlags). Off clears every access bit, which also throws away a real
  // `bicycle=no` — it is a diagnostic, not a way to soften `private`.
  bool honor_access = true;

  // Read `type=restriction` relations and resolve them onto the graph. Off
  // builds the O4 graph exactly, which is what the router's own tests use to
  // show that a restriction is what changed an answer.
  bool honor_turn_restrictions = true;

  /// Read `route=bicycle` relations and mark their member ways' arcs.
  bool bike_routes = true;

  /// Read `highway=traffic_signals` (and signalled crossings) on road nodes and
  /// mark the arcs into a signalled junction; mark unsignalled crossings of
  /// secondary, primary and trunk roads.
  bool traffic_signals = true;
  /// A signal node this far along a way from a junction controls that junction
  /// (signals are often mapped on the approach, not the junction node).
  double signal_reach_m = 30.0;

  /// Synthesise kBeach arcs along the coastline where it borders a beach
  /// polygon, and kBeachAccess arcs from nearby way ends. Off by default, so a
  /// graph built without it is unchanged.
  bool beaches = false;
  /// A coastline node within this of a beach polygon's boundary is on the beach.
  double beach_line_snap_m = 15.0;
  /// A break in a run shorter than this is bridged; an inlet is wider.
  double beach_gap_m = 60.0;
  /// A way end inside a beach polygon or within this of one gets an access arc.
  double beach_access_snap_m = 25.0;
  /// An access arc longer than this is not built.
  double beach_access_max_m = 200.0;

  /// Keep only ways with at least one node inside this box, whole (osmium's
  /// `complete_ways` strategy); costs one more pass over the input. Beach
  /// polygons and coastlines are clipped the same way. Unset reads everything.
  bool clip = false;
  GeoRect clip_box{};

  /// Polled between blocks of the input; returning false stops the build with
  /// kInterrupted. Unset never stops.
  std::function<bool()> keep_going;
};

struct RoadGraphBuildStats {
  int64_t ways_seen = 0;
  int64_t ways_kept = 0;
  /// With `clip`: nodes inside the box, and routable ways dropped for lying
  /// wholly outside it.
  int64_t clip_nodes_inside = 0;
  int64_t ways_clipped = 0;
  int64_t nodes_needed = 0;
  int64_t nodes_resolved = 0;  // < nodes_needed when the extract is clipped
  int64_t edges = 0;
  int64_t edges_dropped_unresolved = 0;

  // Access, reported because a graph that quietly lost its road network looks
  // exactly like a healthy one until a route fails. `ways_dropped_access` is
  // the ways barred to every mode at once; the arc counts are over the
  // finished graph, both directions, so they are twice the edge count.
  int64_t ways_dropped_access = 0;
  int64_t arcs_no_motor_vehicle = 0;
  int64_t arcs_no_bicycle = 0;
  int64_t arcs_no_foot = 0;
  int64_t arcs_private_motor_vehicle = 0;
  int64_t arcs_private_bicycle = 0;
  int64_t arcs_private_foot = 0;
  /// Barrier nodes on a kept road that restrict some mode; those where one
  /// way ends and another passes through (only the ending way takes the
  /// barrier); and the edges that took their access from one.
  int64_t barrier_nodes = 0;
  int64_t barrier_branches = 0;
  int64_t edges_at_barrier = 0;

  // O5e. `ways_ferry` counts the `route=ferry` ways admitted; `ferries_timed`
  // how many of them carried a `duration` the speed came from rather than the
  // class default. Arc counts are over the finished graph, both directions.
  int64_t ways_ferry = 0;
  int64_t ferries_timed = 0;
  int64_t arcs_ferry = 0;
  int64_t arcs_toll = 0;

  /// Arcs by bike provision in their own direction, and arcs whose speed was
  /// posted rather than the class default. Over the finished graph.
  int64_t arcs_bike_shared_lane = 0;
  int64_t arcs_bike_lane = 0;
  int64_t arcs_bike_track = 0;
  int64_t arcs_speed_posted = 0;
  /// `route=bicycle` relations read, and arcs by the route network they carry.
  int64_t bike_route_relations = 0;
  int64_t arcs_bike_route_local = 0;
  int64_t arcs_bike_route_regional = 0;
  int64_t arcs_bike_route_national = 0;
  /// Signal nodes on roads, junctions they control, and arcs by what they meet
  /// at their target.
  int64_t signal_nodes = 0;
  int64_t signalled_junctions = 0;
  int64_t arcs_signal = 0;
  int64_t arcs_crossing_secondary = 0;
  int64_t arcs_crossing_primary = 0;
  int64_t arcs_crossing_trunk = 0;
  /// Arcs by surface.
  int64_t arcs_surface_paved = 0;
  int64_t arcs_surface_compacted = 0;
  int64_t arcs_surface_rough = 0;

  int64_t restrictions_seen = 0;      // type=restriction relations in the input
  int64_t restrictions_applied = 0;   // turns actually forbidden in the graph
  int64_t restrictions_via_way = 0;   // recognised, not applied (see the note)
  int64_t restrictions_unresolved = 0;  // via node or a named way not in the graph
  int64_t restrictions_excepted = 0;  // `except` lets a car through anyway

  /// Beach synthesis; all zero unless RoadGraphBuildOptions::beaches.
  int64_t beach_polygons = 0;
  int64_t beach_relations_skipped = 0;  // multipolygon beaches, not built
  int64_t coastline_ways = 0;
  int64_t beach_runs = 0;
  double beach_run_m = 0.0;
  int64_t beach_access_arcs = 0;        // undirected, one per access point
  int64_t beach_access_unreached = 0;   // near a beach, but no run within beach_access_max_m
};

// Two passes over each input: ways first (to learn which node IDs matter),
// then nodes (to resolve only those). That is what keeps a continent-sized
// extract inside a laptop's memory — never hold every node in the file.
Status BuildRoadGraph(const std::vector<std::string>& inputs,
                      const RoadGraphBuildOptions& options, RoadGraph* out,
                      RoadGraphBuildStats* stats = nullptr);

struct OsmWay;

// ---------------------------------------------------------------------------
// Elevation
// ---------------------------------------------------------------------------

/// Ground elevation in metres at a point; false where the DEM has no data.
/// A seam so fv_routing need not link a DEM reader (fvgraph wires DTED in).
using ElevationSampler = std::function<bool(double lat, double lon, float* metres)>;

struct ElevationOptions {
  /// Spacing of the samples along an arc, normally the DEM's post spacing;
  /// clamped to 10-30 m.
  double sample_step_m = 20.0;
  /// A change smaller than this between counted samples is DEM noise, not
  /// climb (the rule GPS apps use for total ascent).
  double hysteresis_m = 3.0;
};

struct ElevationStats {
  int64_t nodes_sampled = 0;       // elevation read from the DEM
  int64_t nodes_interpolated = 0;  // on bridges/tunnels only, or a DEM void
  int64_t nodes_no_data = 0;       // nothing to interpolate from; set to 0 m
  int64_t edges_structure = 0;     // undirected bridge, tunnel and ferry edges
  int64_t samples = 0;             // interior samples requested
  int64_t samples_missing = 0;     // of which the DEM had no data
  double climb_m = 0.0;            // summed over undirected edges, one direction
};

/// A sampler over `raw` resampled onto a `lat_step` x `lon_step` grid
/// covering `box`, filtered, and read back bilinearly. A morphological
/// opening `open_window` posts square removes anything standing up narrower
/// than the window (buildings in an SRTM-derived surface model), then a
/// closing `close_window` posts square fills pits narrower than it (their
/// radar shadows). A constant slope passes through unchanged; ridges and
/// ravines narrower than the windows are trimmed. A window of 1 or less skips
/// that step. Outside `box`, or next to a post without data, `raw` answers.
/// Returns `raw` itself when the grid would exceed 1e8 posts.
ElevationSampler GroundSampler(const ElevationSampler& raw, const GeoRect& box, double lat_step,
                               double lon_step, int open_window = 11, int close_window = 5);

/// Gives every node an elevation and every arc its climb and descent.
/// Each undirected edge is sampled once along its shape; climb and descent
/// are counted with hysteresis, then the residual to the far node is added so
/// that climb minus descent equals the difference of the end nodes. Bridges,
/// tunnels and ferries are interpolated between their ends, and a node that
/// touches only those (a junction on a viaduct) or a DEM void takes the
/// length-weighted average of its neighbours, i.e. a linear profile along a
/// chain. Replaces any elevation the graph already had.
Status AddElevation(const ElevationSampler& sample, const ElevationOptions& options,
                    RoadGraph* graph, ElevationStats* stats = nullptr);

/// Reads one way's own tags as the builder does and returns, in `forward`, the
/// arc it makes in the way's direction: class, access and golf bits, speed,
/// one-way flags, lanes, surface and bike provision. Returns false when the
/// builder would not keep the way. Refs are not read. Signed routes, signals and
/// crossings come from relations and nodes, so those fields are left clear.
bool ReadWayTags(const OsmWay& way, const RoadGraphBuildOptions& options, RoadArc* forward);

/// What crossing a road of class `met` counts as at an unsignalled junction;
/// links count as nothing.
RoadCrossing CrossingClassOf(RoadClass met);

}  // namespace routing
}  // namespace fv
