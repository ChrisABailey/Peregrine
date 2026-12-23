// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_route_edit.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "fvkit/app/pick.h"
#include "fvkit/app/overlay_host.h"

namespace fv {

namespace {

// How far the cursor must travel before a press becomes a drag, in surface
// pixels, Manhattan. route.py's 3, and the unit matters more than the number:
// below this a press is still a CLICK, so selecting something costs no undo
// entry and does not dirty the document. The user has to mean it.
constexpr int kDragThresholdPx = 3;

// route.py's LEG_KINDS, in its order. Great circle -> rhumb -> straight in the
// projection -> round again: three answers to "what is between these two
// points", and watching them switch over one route is the quickest way to know
// the geodesy is actually running.
constexpr LineKind kLegKindCycle[] = {LineKind::kGreatCircle, LineKind::kRhumb,
                                      LineKind::kSimple};

}  // namespace

RouteEditSession::RouteEditSession(RouteOverlay& overlay) : overlay_(overlay) {}

RouteEditSession::~RouteEditSession() { WaitForDragQuery(); }

// ---------------------------------------------------------------------------
// History
// ---------------------------------------------------------------------------

void RouteEditSession::Record() {
  undo_.push_back(overlay_.waypoints());
  redo_.clear();
  overlay_.set_dirty(true);
}

void RouteEditSession::ClearHistory() {
  undo_.clear();
  redo_.clear();
}

void RouteEditSession::Undo() {
  if (undo_.empty()) return;
  redo_.push_back(overlay_.waypoints());
  std::vector<RouteWaypoint> prev = std::move(undo_.back());
  undo_.pop_back();
  // SetWaypoints drops the plan and keeps the selection only when its label
  // survived, which is exactly what an undo wants: the road was computed for
  // waypoints that are no longer there.
  overlay_.SetWaypoints(std::move(prev));
}

void RouteEditSession::Redo() {
  if (redo_.empty()) return;
  undo_.push_back(overlay_.waypoints());
  std::vector<RouteWaypoint> next = std::move(redo_.back());
  redo_.pop_back();
  overlay_.SetWaypoints(std::move(next));
}

void RouteEditSession::ReleaseEditFocus() {
  CancelDrag();
  has_edit_focus_ = false;
  adding_ = false;
}

// ---------------------------------------------------------------------------
// The edits
// ---------------------------------------------------------------------------

size_t RouteEditSession::InsertIndex() const {
  const std::vector<RouteWaypoint>& wps = overlay_.waypoints();
  for (size_t i = 0; i < wps.size(); ++i) {
    if (wps[i].label == overlay_.selected()) return i + 1;
  }
  return wps.size();
}

std::string RouteEditSession::NewLabel() const {
  const std::vector<RouteWaypoint>& wps = overlay_.waypoints();
  size_t n = wps.size() + 1;
  for (;;) {
    const std::string candidate = "WP" + std::to_string(n);
    bool used = false;
    for (const RouteWaypoint& w : wps) {
      if (w.label == candidate) { used = true; break; }
    }
    if (!used) return candidate;
    ++n;
  }
}

bool RouteEditSession::Delete(const std::string& label) {
  const std::vector<RouteWaypoint>& wps = overlay_.waypoints();
  bool found = false;
  for (const RouteWaypoint& w : wps) {
    if (w.label == label) { found = true; break; }
  }
  if (!found) return false;

  Record();
  std::vector<RouteWaypoint> kept;
  kept.reserve(wps.size() - 1);
  size_t removed = 0;
  for (size_t i = 0; i < wps.size(); ++i) {
    if (wps[i].label == label) removed = i;
    else kept.push_back(wps[i]);
  }
  // Deleting the selected point selects the one before it (or the new first),
  // so repeated Deletes walk back along the route.
  const bool was_selected = overlay_.selected() == label;
  overlay_.SetWaypoints(std::move(kept));
  if (was_selected && !overlay_.waypoints().empty())
    overlay_.SetSelected(overlay_.waypoints()[removed > 0 ? removed - 1 : 0].label);
  return true;
}

std::string RouteEditSession::AddAt(const GeoPoint& position) {
  const std::string label = NewLabel();
  Record();
  std::vector<RouteWaypoint> wps = overlay_.waypoints();
  wps.insert(wps.begin() + static_cast<long>(InsertIndex()),
             RouteWaypoint{label, position});
  overlay_.SetWaypoints(std::move(wps));
  // Selected, so the NEXT add lands after this one and a route is built by
  // clicking along it rather than by re-selecting between every point.
  overlay_.SetSelected(label);
  return label;
}

bool RouteEditSession::MoveTo(const std::string& label,
                              const GeoPoint& position) {
  std::vector<RouteWaypoint> wps = overlay_.waypoints();
  bool found = false;
  for (RouteWaypoint& w : wps) {
    if (w.label == label) {
      w.position = position;
      found = true;
      break;
    }
  }
  if (!found) return false;
  // SetWaypoints drops the plan, and dropping it is the honest thing: a
  // followed road was computed for waypoints that have now moved, so leaving
  // it on screen would show a road line joining somewhere the route is not.
  overlay_.SetWaypoints(std::move(wps));
  return true;
}

// ---------------------------------------------------------------------------
// The plan
// ---------------------------------------------------------------------------

RoutePlanOptions RouteEditSession::BicycleOptions() const {
  RoutePlanOptions options;
  options.cycle_only = true;
  options.avoid_hills_penalty = overlay_.avoid_hills_penalty();
  // The rule file's own bicycle profile when it defines one, so "b" follows
  // tuned weights; the pre-O5c boolean otherwise, which is the same ride
  // priced more crudely. route.py's `_bike_profile`, moved.
  const RoutePlanner* planner = overlay_.planner();
  if (planner != nullptr) {
    for (const std::string& name : planner->profile_names()) {
      if (name == "bicycle") {
        options.profile = name;
        break;
      }
    }
  }
  return options;
}

bool RouteEditSession::FollowRoads() {
  RoutePlanOptions options;
  options.avoid_hills_penalty = overlay_.avoid_hills_penalty();
  return overlay_.FollowRoads(options);
}

bool RouteEditSession::FollowRoadsByBicycle() {
  return overlay_.FollowRoads(BicycleOptions());
}

void RouteEditSession::ToggleAvoidHills() {
  overlay_.SetAvoidHills(!overlay_.avoid_hills());
  if (!overlay_.has_plan()) return;
  if (overlay_.plan().is_bicycle) {
    FollowRoadsByBicycle();
  } else {
    FollowRoads();
  }
}

LineKind RouteEditSession::CycleLegKind() {
  const LineKind now = overlay_.leg_kind();
  const size_t n = sizeof(kLegKindCycle) / sizeof(kLegKindCycle[0]);
  size_t i = 0;
  for (; i < n; ++i) {
    if (kLegKindCycle[i] == now) break;
  }
  // An unknown value (nobody can produce one today) restarts the cycle rather
  // than running off the end.
  const LineKind next = kLegKindCycle[(i + 1) % n];
  overlay_.SetLegKind(next);
  return next;
}

// ---------------------------------------------------------------------------
// Placing a point
// ---------------------------------------------------------------------------

EditPosition RouteEditSession::ResolvePixel(PixelPoint p) const {
  EditPosition out;
  if (!overlay_.has_projection()) return out;
  const MapProjection& proj = overlay_.last_projection();

  // THE SNAP COMES FIRST, because it is the exact answer and the un-projection
  // is the approximate one. A pixel un-projects to wherever that pixel's
  // centre happens to land — the noise a snap exists to remove.
  app::OverlayHost* host = overlay_.host();
  if (host != nullptr && snap_tolerance_px_ > 0.0) {
    const std::vector<app::SnapToItem> candidates =
        host->SnapCandidates(proj, p, snap_tolerance_px_);
    for (const app::SnapToItem& c : candidates) {
      // THE OVERLAY EXCLUDES ITSELF, and without this line no drag can move.
      // `RouteOverlay::SnapToPoint` answers out of what it DREW, and the
      // waypoint being dragged is drawn under the cursor — distance ~0, first
      // in a nearest-first list, every frame. The waypoint would snap to
      // itself and sit still.
      //
      // Excluding the whole overlay rather than only the dragged label is also
      // the right rule on its own terms: two waypoints of ONE route collapsing
      // onto each other is not an edit anybody asked for. Snapping to another
      // route's waypoints — P19's stated payoff, starting a route where the
      // last one ended — is untouched, and so is snapping to a point set.
      if (c.overlay == &overlay_) continue;
      out.position = c.point;
      out.valid = true;
      out.snapped = true;
      out.snapped_to = c.description;
      return out;
    }
  }

  GeoPoint g;
  if (!proj.SurfaceToGeo(p.x, p.y, &g).ok()) return out;
  out.position = g;
  out.valid = true;
  return out;
}

// ---------------------------------------------------------------------------
// Dragging
// ---------------------------------------------------------------------------

bool RouteEditSession::BeginDrag(const std::string& label, PixelPoint at) {
  const RouteWaypoint* found = nullptr;
  for (const RouteWaypoint& w : overlay_.waypoints()) {
    if (w.label == label) { found = &w; break; }
  }
  if (found == nullptr) return false;

  drag_ = Drag{};
  drag_.active = true;
  drag_.label = label;
  drag_.origin = found->position;
  drag_.press = at;
  drag_.moved = false;
  drag_.was_dirty = overlay_.is_dirty();

  live_ = LiveDrag{};
  ++drag_generation_;
  if (overlay_.has_plan() && overlay_.planner() != nullptr) {
    live_.active = true;
    live_.saved_plan = overlay_.plan();
    live_.is_bicycle = live_.saved_plan.is_bicycle;
    // Replanned the way it was planned, as ToggleAvoidHills does.
    if (live_.is_bicycle) {
      live_.options = BicycleOptions();
    } else {
      live_.options.avoid_hills_penalty = overlay_.avoid_hills_penalty();
    }
    const std::vector<RouteWaypoint>& wps = overlay_.waypoints();
    for (size_t i = 0; i < wps.size(); ++i) {
      if (&wps[i] == found) live_.index = i;
    }
    // A plan without one leg per pair cannot be spliced; its legs then show
    // as straight lines between the stops until release.
    if (live_.saved_plan.legs.size() + 1 == wps.size()) {
      live_.base_legs = live_.saved_plan.legs;
    } else {
      for (size_t i = 0; i + 1 < wps.size(); ++i)
        live_.base_legs.push_back({wps[i].position, wps[i + 1].position});
    }
  }

  // Once the press is taken every move belongs to this overlay, whatever is
  // drawn on top of it and wherever the cursor wanders. Without a host (a
  // plain script) the gesture still works, uncaptured.
  if (app::OverlayHost* host = overlay_.host()) host->CaptureMouse(overlay_);
  return true;
}

bool RouteEditSession::DragTo(PixelPoint at) {
  if (!drag_.active) return false;
  if (!drag_.moved) {
    if (std::abs(at.x - drag_.press.x) + std::abs(at.y - drag_.press.y) <
        kDragThresholdPx) {
      return true;  // a still hand: still just a click
    }
    // The first real movement is what makes this an EDIT. One undo snapshot
    // per drag, taken HERE rather than at the press, so the whole drag undoes
    // as the single thing the user did.
    Record();
    drag_.moved = true;
  }
  const EditPosition p = ResolvePixel(at);
  if (!p.valid) return true;  // off the projection: hold position
  MoveTo(drag_.label, p.position);
  if (live_.active) {
    // The legs beside the waypoint are straight until a query for this
    // position comes back.
    const std::vector<RouteWaypoint>& wps = overlay_.waypoints();
    live_.touched.clear();
    if (live_.index > 0)
      live_.touched.push_back({wps[live_.index - 1].position, wps[live_.index].position});
    if (live_.index + 1 < wps.size())
      live_.touched.push_back({wps[live_.index].position, wps[live_.index + 1].position});
    live_.touched_pending = true;
    ++live_.posted;
    live_.last_move = std::chrono::steady_clock::now();
    ShowPreview();
    if (drag_pause_ms_ == 0) StartLegQuery();
  }
  return true;
}

bool RouteEditSession::EndDrag(PixelPoint at) {
  if (!drag_.active) return false;
  if (drag_.moved) DragTo(at);  // commit the release position
  const bool replan = live_.active && drag_.moved;
  const RoutePlanOptions options = live_.options;
  live_ = LiveDrag{};
  ++drag_generation_;
  drag_ = Drag{};
  if (app::OverlayHost* host = overlay_.host()) host->ReleaseMouse(overlay_);
  if (replan) {
    // The whole route, not a splice of the previews: the through route binds
    // turn restrictions at every stop, so the result matches a fresh replan.
    overlay_.ClearDragPreview();
    overlay_.FollowRoads(options);
  }
  return true;
}

bool RouteEditSession::CancelDrag() {
  if (!drag_.active) return false;
  const Drag d = drag_;
  drag_ = Drag{};
  if (app::OverlayHost* host = overlay_.host()) host->ReleaseMouse(overlay_);
  const bool restore_plan = live_.active;
  RoutePlan saved_plan = std::move(live_.saved_plan);
  live_ = LiveDrag{};
  ++drag_generation_;

  if (!d.moved) return true;  // nothing happened; nothing to undo
  if (!undo_.empty()) {
    // The snapshot the first move pushed IS the pre-drag route, so spending it
    // restores the position and the history in one step.
    std::vector<RouteWaypoint> before = std::move(undo_.back());
    undo_.pop_back();
    overlay_.SetWaypoints(std::move(before));
  } else {
    MoveTo(d.label, d.origin);
  }
  if (restore_plan) overlay_.RestorePlan(std::move(saved_plan));
  if (overlay_.is_dirty() && !d.was_dirty) overlay_.set_dirty(false);
  return true;
}

void RouteEditSession::ShowPreview() {
  RouteDragPreview preview;
  preview.is_bicycle = live_.is_bicycle;
  const size_t first = live_.index > 0 ? live_.index - 1 : 0;
  preview.legs = SpliceLegs(live_.base_legs, first, live_.touched);
  preview.pending.assign(preview.legs.size(), false);
  for (size_t i = 0; i < live_.touched.size() && first + i < preview.pending.size(); ++i)
    preview.pending[first + i] = live_.touched_pending;
  overlay_.SetDragPreview(std::move(preview));
}

void RouteEditSession::StartLegQuery() {
  if (query_.pending || !live_.active || live_.shown == live_.posted) return;
  const RoutePlanner* planner = overlay_.planner();
  if (planner == nullptr) return;
  if (query_.thread.joinable()) query_.thread.join();

  std::vector<GeoPoint> stops;
  for (const RouteWaypoint& w : overlay_.waypoints()) stops.push_back(w.position);
  const RoutePlanOptions options = overlay_.PlanOptionsFor(live_.options);
  const size_t index = live_.index;
  auto result = std::make_shared<LegResult>();

  query_.pending = true;
  query_.generation = drag_generation_;
  query_.seq = live_.posted;
  query_.result = result;
  query_.thread = std::thread([planner, stops = std::move(stops), index, options, result]() {
    result->plan = planner->PlanLegsAround(stops, index, options);
    result->done.store(true, std::memory_order_release);
  });
}

void RouteEditSession::WaitForDragQuery() {
  if (query_.thread.joinable()) query_.thread.join();
}

bool RouteEditSession::drag_replan_pending() const {
  return query_.pending || (live_.active && live_.shown != live_.posted);
}

bool RouteEditSession::PollDrag() {
  bool changed = false;
  if (query_.pending && query_.result->done.load(std::memory_order_acquire)) {
    if (query_.thread.joinable()) query_.thread.join();
    query_.pending = false;
    const std::shared_ptr<LegResult> result = std::move(query_.result);
    // Only the newest position's legs are shown; an older one's would join
    // the route somewhere the waypoint no longer is.
    if (live_.active && query_.generation == drag_generation_ &&
        query_.seq == live_.posted) {
      std::vector<std::vector<GeoPoint>>& legs = result->plan.legs;
      // A leg that would not route at all keeps its straight line, drawn as
      // a road leg like the per-pair fallback draws it.
      if (legs.size() == live_.touched.size()) live_.touched = std::move(legs);
      live_.touched_pending = false;
      live_.shown = live_.posted;
      ShowPreview();
      changed = true;
    }
  }
  if (live_.active && !query_.pending && live_.shown != live_.posted) {
    const auto rested = std::chrono::steady_clock::now() - live_.last_move;
    if (drag_pause_ms_ == 0 || rested >= std::chrono::milliseconds(drag_pause_ms_))
      StartLegQuery();
  }
  return changed;
}

// ---------------------------------------------------------------------------
// The Overlay input SPI
// ---------------------------------------------------------------------------

bool RouteEditSession::OnMouseDown(const MouseEvent& e) {
  // Not the overlay being edited: a click on it is somebody else's business
  // (the pick session's, usually). Declining is what lets two routes be open
  // at once without both eating the same click.
  if (!has_edit_focus_) return false;

  const PixelPoint at{e.x, e.y};
  if (adding_) {
    // Stays armed: each click adds a point until the tool is turned off.
    const EditPosition p = ResolvePixel(at);
    if (!p.valid) return true;
    AddAt(p.position);
    return true;
  }

  // ONE hit test, shared with the hover and the context menu.
  std::vector<app::HitItem> hits;
  if (overlay_.has_projection()) {
    overlay_.HitTestPoint(overlay_.last_projection(), at, pick_tolerance_px_,
                          hits);
  }
  if (hits.empty()) return false;

  const app::HitItem* nearest = &hits.front();
  for (const app::HitItem& h : hits) {
    if (h.distance_px < nearest->distance_px) nearest = &h;
  }
  const std::string label = overlay_.LabelForFeature(nearest->feature);
  if (label.empty()) return false;

  overlay_.SetSelected(label);
  // A press on a waypoint is the START of a drag, not yet a move.
  BeginDrag(label, at);
  return true;
}

std::string RouteEditSession::HintAt(PixelPoint p) {
  if (!has_edit_focus_) return std::string();
  if (adding_) return "Add waypoint";
  if (!overlay_.has_projection()) return std::string();
  // The same hit test and nearest-wins rule a press uses.
  std::vector<app::HitItem> hits;
  overlay_.HitTestPoint(overlay_.last_projection(), p, pick_tolerance_px_, hits);
  if (hits.empty()) return std::string();
  const app::HitItem* nearest = &hits.front();
  for (const app::HitItem& h : hits)
    if (h.distance_px < nearest->distance_px) nearest = &h;
  const std::string label = overlay_.LabelForFeature(nearest->feature);
  if (label.empty()) return std::string();
  return (overlay_.selected() == label ? "Move waypoint " : "Select waypoint ") + label;
}

bool RouteEditSession::OnMouseMove(const MouseEvent& e) {
  return DragTo(PixelPoint{e.x, e.y});
}

bool RouteEditSession::OnMouseUp(const MouseEvent& e) {
  return EndDrag(PixelPoint{e.x, e.y});
}

bool RouteEditSession::OnKeyDown(const KeyEvent& e) {
  if (!has_edit_focus_) return false;

  if (e.key == Key::kEscape) {
    // Escape backs out of one thing at a time — the mode first, since that is
    // the one that changes what a click will do. A drag in flight outranks
    // even that: the manager gives the CAPTURING overlay the key first
    // precisely so a gesture can be cancelled.
    if (CancelDrag()) return true;
    if (adding_) {
      adding_ = false;
      return true;
    }
    if (overlay_.has_plan() || !overlay_.status().empty()) {
      overlay_.ClearRoads();
      return true;
    }
    if (!overlay_.selected().empty()) {
      overlay_.SetSelected(std::string());
      return true;
    }
    return false;  // nothing to cancel: let the app quit
  }
  if (e.ctrl && e.key == 'Z') {
    if (e.shift) {
      Redo();
    } else {
      Undo();
    }
    return true;
  }
  // A chord is a menu shortcut (Cmd+R is not R), so it goes back to the shell.
  if (e.ctrl || e.alt || e.meta) return false;
  if (e.key == 'A') {
    adding_ = !adding_;
    return true;
  }
  if (e.key == 'R') {
    FollowRoads();
    return true;
  }
  if (e.key == 'G') {
    CycleLegKind();
    return true;
  }
  if (e.key == 'B') {
    FollowRoadsByBicycle();
    return true;
  }
  if (e.key == 'H') {
    if (!overlay_.MayHaveElevation() && !overlay_.avoid_hills()) return false;
    ToggleAvoidHills();
    return true;
  }
  if (e.key == 'U') {
    if (e.shift) {
      Redo();
    } else {
      Undo();
    }
    return true;
  }
  if (overlay_.selected().empty()) return false;
  if (e.key == Key::kDelete || e.key == Key::kBackspace || e.key == 'D') {
    Delete(overlay_.selected());
    return true;
  }
  return false;
}

}  // namespace fv
