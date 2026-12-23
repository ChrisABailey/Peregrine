// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// RouteKit/fv_route_editor.h — the route tool palette for desktop shells.
///
/// The `OverlayEditor` the EditorManager activates for `fv.route`; the C++
/// form of route.py's `RouteEditor`. It holds no editing state: every tool
/// acts on the edited route's `RouteEditSession`, which also takes the
/// gestures and keys.
#pragma once

#include <functional>
#include <vector>

#include "fvkit/app/editor.h"
#include "fvkit/app/type_registry.h"

namespace fv {

class RouteOverlay;

/// The shell's Route Key window as an editor tool: `toggle` shows or hides
/// it and `shown` reports whether it is showing. Unset, there is no tool.
struct RouteKeyToggle {
  std::function<void()> toggle;
  std::function<bool()> shown;
};

class RouteEditor : public app::OverlayEditor {
 public:
  /// `edited` answers the route being edited, or null. `open_profile`, when
  /// set, opens the route elevation profile and enables its tool.
  explicit RouteEditor(std::function<RouteOverlay*()> edited,
                       std::function<void()> open_profile = nullptr);
  /// As above, with a Route Key tool that runs `key`.
  RouteEditor(std::function<RouteOverlay*()> edited, std::function<void()> open_profile,
              RouteKeyToggle key);

  Status Activate() override;
  Status Deactivate() override;
  /// Add, delete, leg type, follow roads (car or bicycle), straight legs,
  /// undo, redo, the elevation profile and the route key, each with an icon
  /// and enabled only when it can act.
  std::vector<app::MenuNode> Tools() const override;

  bool active() const { return active_; }

 private:
  std::function<RouteOverlay*()> edited_;
  std::function<void()> open_profile_;
  RouteKeyToggle key_;
  bool active_ = false;
};

/// Gives the registered `fv.route` type a `RouteEditor` over the route
/// `editors` is editing; `open_profile` is handed to each editor. kNotFound
/// when `fv.route` is not registered.
Status RegisterRouteEditor(app::OverlayTypeRegistry& registry, app::EditorManager& editors,
                           std::function<void()> open_profile = nullptr);
/// As above, with the Route Key tool `key` on each editor.
Status RegisterRouteEditor(app::OverlayTypeRegistry& registry, app::EditorManager& editors,
                           std::function<void()> open_profile, RouteKeyToggle key);

}  // namespace fv
