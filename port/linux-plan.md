<!-- SPDX-License-Identifier: LGPL-3.0-or-later
     Copyright (C) 2026 Chris Bailey
     Part of Peregrine, a cross-platform port of FalconView(tm).
     See COPYING.LESSER and NOTICE.md for the full licensing picture. -->

# Linux plan (LX) — PeregrineGtk, the Linux desktop shell

**Status: APPROVED, 2026-10-07.** The Linux counterpart of the macOS app in
`port/desktop-plan.md` (the DK plan). That plan's architecture, decisions K1–K14 and §1 user
interface apply here unchanged; this file adds only what is Linux-specific and how the Linux
work runs alongside the mac work.

## Goal

`port/apps/PeregrineGtk` — a GTK4 (gtkmm-4, decision K3) shell over the same DeskKit/ViewKit
core as `port/apps/Peregrine` (AppKit). The two apps are one product on two toolkits: same
commands, menus, shortcuts (Ctrl for ⌘), status bar, settings keys, workspace files and
command-line options. Only the widgets, the look and the build/dev tools differ.

## Who works where

Two sessions run at once on different repositories:

| | Mac session | Linux session |
|---|---|---|
| Repository | FVW (private, the source of truth) | Peregrine on GitHub (a curated subset of FVW) |
| Owns | DeskKit/ViewKit API design, `port/apps/Peregrine`, `port/PORTING.md`, the plans | `port/apps/PeregrineGtk`, Linux-only CMake, Linux fixes in shared code |
| Delivers by | commit to FVW, then `sync_peregrine.py` to Peregrine | branch `linux/<topic>` + pull request on Peregrine |

**The sync overwrites Peregrine.** `port/tools/sync_peregrine.py --apply` copies FVW's bytes
over Peregrine and deletes any file FVW does not have (only the root `README.md`,
`CMakeLists.txt`, `.gitignore`, `.clangd`, `PrivacyPolicy.md`, `CLAUDE.md` and `Screenshots/` are
Peregrine-owned). So every merged Linux PR is copied into FVW before the next sync:

```sh
# in FVW, for each merged PR (paths are identical in both repositories)
git -C ../Peregrine fetch
git -C ../Peregrine format-patch <base>..<merge> --stdout -- . ':!CMakeLists.txt' | git am -3
```

Safety net: the sync script refuses `--apply` while any file changed in Peregrine since its
last `Sync:` commit differs from FVW, or while anything under `port/apps/PeregrineGtk/` would
change, and lists the paths; back-port first. `--overwrite-downstream` discards that work and
is used only on Chris's word. A change to the
Peregrine-owned root `CMakeLists.txt` is copied into FVW's root `CMakeLists.txt` by hand.

## Rules for the Linux session

1. **Branch and PR, never push to `main`.** One topic per PR. The PR description ends with a
   **Ledger notes** section (what landed, what is open, any decision the mac side must make);
   the mac session writes it into `port/PORTING.md`.
2. **Do not edit** `port/PORTING.md`, `port/*-plan.md`, `third_party/`, or
   `port/apps/Peregrine/` (the mac app; it cannot be built on Linux). Proposed plan changes go
   in the PR description.
3. **Shared code changes are small, separate commits** with a title naming the module
   (`DeskKit: …`, `ViewKit: …`, `fvkit: …`), so they back-port and review on their own.
4. **Shared APIs change additively.** Add a method or overload; do not rename, remove or change
   the meaning of anything the Swift shell calls (`fv_desk_host.h` and everything it reaches).
   The mac app is not built in the Linux environment, so a break there is invisible to you.
   If an API is wrong for GTK, add the right one and note in the PR that the old one can go.
5. **Logic goes in C++ under `port/`, not in the shell** (DK plan "the per-OS layer contains
   only what the OS forces to be per-OS"). If the GTK shell needs a decision the mac shell also
   makes (a default, a label, a rule), it moves into DeskKit with a gtest, and both shells
   call it. A FakeDesk test comes before the GTK widget that shows the feature.
6. **The whole suite stays green on Linux.** `ctest` before every PR. Tests that need map data
   `GTEST_SKIP()` without it — Peregrine ships none — and a new test that needs data does the
   same.
7. **Comments** follow the style in `CLAUDE.md`.

## `#ifdef` policy

Shared code (`port/` outside `port/apps/*`, and `fvw_core/`) is compiled on macOS, iOS, Linux
and Windows. The order of preference when Linux needs something different:

1. **Write it portably.** Standard C++17 and `<filesystem>` first. Most "Linux fixes" so far
   (include case, `fpos_t`, `min`/`max`, PIC) were portable fixes, not guards.
2. **Move the difference to the shell or to data.** Per-OS behaviour that is a UI or OS
   service (dialogs, paths shown to the user, fonts, clipboard) is a `DeskShell` method or a
   setting the shell supplies, not a guard in DeskKit.
3. **Guard narrowly when 1 and 2 cannot work** (a libc or compiler difference):
   - Test the feature or the platform, not the toolchain: `__has_include(<…>)` where a header
     decides it; else `_WIN32`, `__APPLE__`, `__linux__`. Do not write `#ifndef __APPLE__` to
     mean Linux — Windows takes that branch too.
   - Keep the guarded region to a few lines, with a one-line comment giving the reason.
   - The macOS branch keeps its exact current behaviour (bit-faithful output is tested there).
   - Prefer one guarded helper used everywhere over the same guard repeated at call sites.
   - `fv_desk_host.h` shows the pattern: `#if __has_include(<swift/bridging>)` with no-op
     fallbacks, so the header is plain C++ for GTK.
4. **Do not grow `port/include/fv_compat.h`** and do not guard `third_party/` (it is frozen);
   a `third_party` workaround goes in that module's CMake (e.g. the forced `<stdio.h>` in
   `port/geotrans/CMakeLists.txt`). If a shim seems unavoidable, propose it in the PR.
5. **Never `#ifdef` a test away.** A test that cannot run on a platform calls `GTEST_SKIP()`
   with the reason.

CMake follows the same rule: `if(CMAKE_SYSTEM_NAME STREQUAL "Linux")` around Linux-only
targets, nothing in a shared module's CMake that changes the mac build.

## Keeping the two apps compatible

What must match (a difference here is a bug in one of the two shells):

- **Commands, menus and shortcuts** — generated from DeskKit's command registry and menu model;
  neither shell hand-builds a menu item that is not a DeskKit command. Shortcuts are written
  once (⌘ on mac, Ctrl on Linux) by DeskKit.
- **The map widget contract** — the order the mac shell uses: `Resize` on size/scale change,
  `Tick()` once per frame clock (GTK: `add_tick_callback`), repaint on `redraw`, paint the last
  frame through `Placement()`, status bar from the four `Status*()` strings.
- **Input vocabulary** — drag pans; precise scroll (touchpad, `GDK_SCROLL_UNIT_SURFACE`) pans;
  a wheel notch, Page Up and Page Down step the ladder about the cursor; pinch
  (`Gtk::GestureZoom`) previews live and settles on the nearest step.
- **Files and settings** — the same settings keys, `user-settings.json`, workspace format and
  `overlays.json`/`map-groups.json` manifests. Locations come from `fv::DefaultSettingsPaths()`
  (XDG on Linux); the shell does not invent its own.
- **Command line** — `--catalog <path>`, `--center lat,lon[,scale]`, `--shot <png>` with the
  same meaning as in `port/apps/Peregrine/README.md`.
- **Layout** — mirror the mac app's file split where a counterpart exists
  (`MapCanvasView.swift` → `map_canvas.{h,cpp}`, `MapWindowController.swift` →
  `map_window.{h,cpp}`, `AppDelegate.swift` → `application.{h,cpp}`), so a change to one shell
  points at the file to change in the other.

What may differ:

- Look and conventions: GNOME HIG (header bar, `Gtk::PopoverMenuBar` from a `Gio::Menu` built
  off DeskKit's menu model, `Gtk::FileDialog`) versus the macOS HIG.
- Build and tools: a plain CMake target (`peregrine-gtk`) versus the Xcode project; the Linux
  session's dev tools (Xvfb/Broadway for `--shot`, gdb, sanitizers) versus Xcode.
- Pixel conversion: the frame is premultiplied RGBA8; cairo wants premultiplied ARGB32 in
  native byte order, so the GTK blit swizzles (or uses `Gdk::MemoryTexture` with
  `R8G8B8A8_PREMULTIPLIED`). This stays in the shell.

## Environment

Ubuntu 24.04 or later:

```sh
sudo apt-get install -y build-essential cmake ninja-build pkg-config libgtkmm-4.0-dev xvfb
cmake -B build -G Ninja && cmake --build build -j && ctest --test-dir build -j8
xvfb-run -a build/port/apps/PeregrineGtk/peregrine-gtk --shot /tmp/shot.png
```

No map data ships, so the cloud session proves layout, menus, input and the empty-catalog
render; the same-workspace-renders proof with real data (DK7) is run on a machine with
`testdata/`.

## Plugin overlay parity (PX, `port/plugin-parity-plan.md`)

Package overlays of every kind now get editors, keys, Get Info, undo and their own icons
(PX1–PX7, mac proven). Almost all of it lives in DeskKit and fvkit, so the GTK shell already
has it: the editor's mode button and palette come through `DefaultToolbarLayout` and the menu
model; Edit ▸ Undo is a DeskKit command; a plugin's cross-thread redraw is turned into an
invalidate by `Desk::FlushOverlayRedraw()` inside `DeskHost::Tick`; pointer moves reach an
editor only while a button is down (Desk decides). What is left for the shell:

- **Package icons.** DeskKit hands every toolbar `MenuItem.icon`, and the Layers panel's
  icons, either as a symbolic name or as the absolute path of a `.svg`, `.png` or `.pdf`
  inside an installed package (`OverlayTypeDesc::resource_dir` resolves a tool's relative
  path first). The mac (`CommandToolbarItem.image(for:)`) loads a path beginning with `/`
  once, cached by path (failures too), scales it to 18 pt high keeping its aspect, and draws
  SVG and PDF as template images that follow light and dark; PNG keeps its colours. GTK:
  where `IconNameFor` is called (`map_window.cpp` toolbar, `layers_panel.cpp`), an absolute
  path becomes a `Gtk::Image` from `Gdk::Texture::create_from_filename` (SVG through the
  gdk-pixbuf rsvg loader, PNG direct); PDF may fall back to the label. Recolour SVG/PDF art
  to the theme foreground where cheap (`Gtk::IconPaintable` or a symbolic-style CSS filter).
- **Keys to editors.** `MapCanvas` already maps keyvals to the virtual-key codes `fv_key_event`
  documents; check that Return, Escape, Delete and the arrows reach a package editor
  (analysis-py: Return finishes a line, Escape cancels).
- **Options choice rows.** The mac Options window sent "true"/"false" for every choice row
  because it tested `NSButton` before `NSPopUpButton`; `options_window.cpp` builds
  `Gtk::CheckButton` and `Gtk::DropDown` separately, so this is a check, not a fix.
- **Shipped packages.** `port/packages/osm-overlay` (package `peregrine.osm`, a native
  overlay that draws the catalog's OSM coverage with its own style sheet) is staged by CMake
  into `build/packages/peregrine.osm` with `lib/linux-x86_64` or `lib/linux-aarch64`. The mac
  app bundles `build/packages` as `Resources/packages` and passes it to
  `DeskHost::LoadPackages` as the system directory; GTK does not call `LoadPackages` yet, and
  when it does its system directory is `build/packages` in the tree and the installed
  `share/peregrine/packages` (CPack component `peregrine`) otherwise.
  `port/packages/ais-overlay` (package `peregrine.ais`, AIS6: live AIS traffic from Open
  Waters and a local NMEA receiver, collision alarm) builds only when CMake finds libcurl
  (`libcurl4-openssl-dev` or similar); it fetches the Open Waters stream itself, so the GTK
  shell needs no SSE code. Its alarms arrive as `DeskShell::ShowNotice`; nothing else in the
  GTK shell changes. It appears once GTK calls `LoadPackages`.

- **Python bridge in the .deb** (Chris 2026-12-23: yes, ship it). Install
  `libperegrine_python.so` in the `peregrine` component beside `libperegrine_core`, where
  `DefaultPythonBridgePath()` looks for it (the directory of the library holding DeskKit),
  together with whatever the bridge needs at run time that the system Python lacks. The
  libpython dependency comes from dpkg-shlibdeps; check that `Depends` names the distro's
  `libpython3.x` and nothing from the build tree. The shipped Python packages
  (`peregrine.coverage`, analysis-py if it ships) then load in an installed app instead of
  listing as *unavailable*. CI's `.deb` job installs the package and proves one Python package
  loads.

Proof: with `port/sdk/examples` linked, the rangerings-c editor's mode button shows
`rings.svg` and its Show Labels tool `labels.svg`; analysis-py's palette (Line, Path, Area,
Viewshed, Profile) draws a line with clicks and Return, a vertex drag undoes from Edit ▸ Undo,
and a viewshed computes in the background and appears without moving the mouse. Requires the
Python bridge on Linux for analysis-py; without it the package lists as *unavailable* and
only the C example is proven.

## Ownship and moving maps (OS, `port/ownship-plan.md`)

The DeskKit side is done and mac-proven (OS1–OS4, OS3b, OS6, OS7). Most of it already reaches
GTK through DeskKit:
- the moving map is a file type (File ▸ New ▸ Moving Map; Open on `.gpx`/`.nmea`; Save
  writes GPX);
- its editor tools come through `DefaultToolbarLayout` and the menu model;
- feed restarts and replay play inside `DeskHost::Tick`;
- the trail dots are drawn by the overlay;
- View ▸ Ownship… (Ctrl+Shift+M) is a DeskKit command.

Three things are left for the shell:

- **Ownship window** (mirror `OwnshipWindow.swift` as `ownship_window.{h,cpp}`). A floating,
  non-modal window titled "Ownship", about 420 px wide.
  - `MapWindow::Handle`: on `t.ownship_requested && host_->TakeOwnshipRequest()` show or raise
    it (`ShowPanel`); on `t.ownship_changed` call its `Reload()`.
  - Rows from `HostOwnshipPanel`: Mode (`status`), Source (`source`, "—" when empty), Time,
    Position, Altitude, Heading, Speed. A small dim "derived" label sits beside the heading,
    shown only when `heading_derived`.
  - Time row: Go to start, Play/Pause, Go to end buttons; a `Gtk::Scale` over
    `[start_s, max(end_s, start_s + 1)]` at `clock_s`; the `clock_text` label; and a rate
    `Gtk::DropDown` of `OwnshipRateLabel(0 … OwnshipRateCount()-1)`, selected at `rate_index`.
    When `rate_index` is -1, show `rate_label` with nothing selected.
  - All of the time row is insensitive unless `clock_enabled`.
  - Actions: start → `SeekReplay(start_s)`, end → `SeekReplay(end_s)`, play →
    `SetReplayPlaying(!playing)`, scale `value-changed` → `SeekReplay(value)`, rate →
    `SetOwnshipRate(index)`.
  - Block the scale's and drop-down's signals while `Reload()` sets them, or every reload
    seeks.
- **Feed dialog.** `HostOptionsKind` has a third kind, `kOptionsFeed = 2` (a moving map's
  Feed… tool). `map_window.cpp` handles only kinds 0 and 1 today, so add a third panel slot
  that reuses `OptionsWindow` with kind 2. Its title is "Moving Map Feed"
  (`options_window.cpp` names only Map/Overlay). The fields come from the same options model,
  and Apply restarts only that map.
- **Icons.** Add `main_menu.cpp` `kIcons` entries for `course_up`, `continuous`,
  `snap_to_road`, `trail_dots`, `listen`, `feed` and `ownship`. Pick Adwaita symbolic names;
  a missing one falls back to the label. Trail Line and Auto Centre have no icon and stay in
  the editor menu only.

Proof, with `testdata/kiawah_cycle.gpx` (it ships in Peregrine's `testdata/`):
- Opening it lands on its last fix with the whole ride in trail dots.
- In the Ownship window, scrub back: the dots after the clock turn faint. Play at 10× and
  pause.
- Trail Dots in the editor toggles the dots.
- New ▸ Moving Map on the demo feed draws a growing trail. Feed… switches it to `nmea_udp`
  port 10110, Apply restarts only that map, and a phone app broadcasting NMEA (GPS2IP or
  similar) moves the ship. Listen off pauses it, and the status bar says "paused".
- `--shot` cannot open a file, so the window and dialog are proven by hand.

## Web feature layers (WF, `port/web-features-plan.md`)

WF1–WF6 are done and mac-proven: a feature layer can come from an OGC API – Features service
or an Esri FeatureServer/MapServer, cached per service in a GeoPackage, and Overlay ▸ Add
Web Layer… lists a service's layers and opens the ticked ones. Everything except the dialog
is shared code that already builds on Linux:

- fvkit: the registry (`feature_source.h`, now with `FeatureSourceDesc::list`), the OGC API
  and Esri clients, `RemoteFeatureLayer` and its cache (`fvkit/feature/web/`). Cache files go
  under `desk::DefaultUserCacheDir()`, which is `$XDG_CACHE_HOME/peregrine` on Linux, in
  `web-features/<hash>.gpkg`.
- The `peregrine.web` package (`port/packages/web-features`, libwebfeatures with the libcurl
  `IHttpClient`). Its CMake builds only when it finds libcurl and stages
  `build/packages/peregrine.web` with `lib/linux-x86_64` or `lib/linux-aarch64`.
- DeskKit `fv_desk_web_layers.{h,cpp}`: `WebLayerConnection` (lists on its own worker
  thread; the UI thread polls it inside `DeskHost::Tick`), recent URLs, and the status-line
  text, which the existing status bar already shows. Commands `overlay.add_web_layer`
  (Overlay menu), `layers.refresh` and `layers.reset_service_style` (layer context menu)
  come through the menu model like every other command.

What is left for the Linux session:

- **Prerequisite: load packages.** The web source is registered by the `peregrine.web`
  package, so nothing claims an `https://` spec until the GTK shell calls
  `DeskHost::LoadPackages(system_dir, "", version)` once after `LoadSettings` and
  `StartLog`, as the mac does in `MapWindowController.init`. The system directory is
  `build/packages` when run from the tree and the installed `share/peregrine/packages`
  otherwise (the LX-PX bullet above). Until then Add Web Layer… is disabled, because its
  command is enabled only while a registered source can list (`AnyFeatureSourceLists`).
- **Dependencies.** The root README's apt list names `libcurl4-openssl-dev`; add it to the CI
  matrix's package list in `.github/workflows/linux.yml`. The .deb should install
  `build/packages/peregrine.web` under `share/peregrine/packages` and depend on `libcurl4`
  (or `libcurl4t64` on 24.04).
- **Add Web Layer window** (mirror `AddWebLayerWindow.swift` as
  `add_web_layer_window.{h,cpp}`). A floating, non-modal window titled "Add Web Layer",
  about 640 × 420, minimum 460 × 300.
  - `MapWindow::Handle`: on `t.web_requested && host_->TakeAddWebLayerRequest()` show or
    raise it through `ShowPanel` and put the cursor in the URL field with its text selected;
    on `t.web_changed` call its `Reload()` if it exists.
  - Top row: a URL entry with a drop-down of the remembered services (`WebRecentUrl(0 …
    WebRecentCount()-1)`, most recent first; GTK 4.10+ — a `Gtk::Entry` with a
    `Gtk::MenuButton` popover, as `QueryBuilderPanel` does for sample values). Fill the entry
    with `WebRecentUrl(0)` when it is empty. Placeholder: "OGC API – Features or Esri
    FeatureServer / MapServer URL". Then a small `Gtk::Spinner` and a Connect button.
  - Connect (button or Enter in the entry) calls `WebConnect(text)`. A non-empty return is
    an immediate refusal (blank, or not a URL any source claims); show it in the status
    label. Otherwise `Reload()`; the listing finishes on a later tick (`web_changed`).
  - A list of rows (`Gtk::ColumnView` or a `Gtk::ListBox` of grids): a check button
    (`WebLayerChosen(i)`, toggling calls `SetWebLayerChosen(i, on)`), Layer
    (`WebLayerTitle`), Geometry (`WebLayerGeometry`, may be empty) and Id (`WebLayerId`),
    titles ellipsized at the end. Selecting a row shows `WebLayerDescription(i)` in a dim
    wrapping label under the list, up to three lines. Activating a row (double-click or Enter)
    ticks that row alone and adds it.
  - Bottom row: the status label (`WebStatus()`: "Connecting to …", "3 layers", the error,
    or "The service offers no feature layers"), then Close (Escape) and Add (the default
    widget). Add is sensitive only while some row is ticked.
  - `Reload()`: spinner spinning and Connect insensitive while `WebState() == 1`; status
    label from `WebStatus()`; rebuild the rows; update Add and the description. Block the
    check buttons' signals while it sets them.
  - Add calls `AddWebLayers()`; on "" hide the window. A non-empty return is the error of
    the first layer that failed to open (the ticked layers after it are not opened): show it
    in the status label and refill the recent list, since the URL is remembered anyway.
  - Hiding the window calls `WebCancel()`, so a slow listing stops.
- **Context menu entries.** Refresh and Reset to Service Style appear in the layer menu
  `LayerMenuEntryAt` already returns; the Layers panel's popover needs no change. Both are
  disabled for a layer that is not a web layer.

Proof (by hand; no test touches the network):
- Add Web Layer… with
  `https://mapservices.weather.noaa.gov/eventdriven/rest/services/WWA/watch_warn_adv/FeatureServer`
  lists two layers, both "Multi-area". Ticking WatchesWarnings and Add draws the warnings in
  the service's colours, and the status bar shows "Loading N web tiles" until they arrive.
- `https://api.weather.gc.ca` lists many collections. LTCE – Snowfall opens, and
  Properties ▸ Symbology ▸ Varies by class offers the numeric `RECORD_SNOWFALL`.
- `https://services6.arcgis.com/ssFJjBXIUyZDrSYZ/arcgis/rest/services/Class_Airspace/FeatureServer`
  (FAA) opens one area layer of about 6,000 features.
- A typo'd host gives the error in the status label and Connect is usable again.
- Close during "Connecting to …" stops the listing; reopening the dialog shows the old
  rows gone.
- Workspace ▸ Save, quit, reopen: the web layer comes back from its URL, with the user's
  style if one was changed. Reset to Service Style on it restores the service's colours, and
  Edit ▸ Undo undoes that in one step.

## Magnifier (MG, `port/magnifier-plan.md`)

MG1, MG2 and MG4 are done and mac-proven: Tools ▸ Magnifier (⌥⌘M on the mac, `<Primary><Alt>m`
here; also a toolbar toggle) shows a circular lens that redraws the map and its overlays at 2×,
4× or 8× about the point under its centre, ringed by a collar that warps the lens scale out to
the map scale. Everything except drawing the lens and routing input to it is shared code that
already builds on Linux:

- ViewKit `fv_view_lens.{h,cpp}`: `view::Lens` (geometry, clamping, magnification steps) and
  `view::ComposeCollar`, which composes the collar into the lens frame.
- DeskHost runs a second render worker for the lens. `HostTick::lens_frame` says a newer lens
  image is ready; it fires for a new lens render, a new main frame, a change in `Placement()`
  and a lens move, so the shell only re-copies the image.
- The command `map.magnifier` (checkable, Tools menu after Overlay Manager, toolbar after the
  layers toggle, icon `magnifier`) and the Map options page "Magnifier" (`magnifier.chart`,
  `magnifier.zoom`) already come through the menu model and the options window. The command
  works on Linux today; nothing is drawn.

What is left for the Linux session, all in `map_canvas.{h,cpp}` and `main_menu.cpp`
(mirror `MapCanvasView.swift`: `showLensFrame`, `placeLens`, `mouseDown/Dragged/Up`,
`scrollLens`):

- **Icon.** Add `{"magnifier", "zoom-in-symbolic"}` (or `system-search-symbolic`) to
  `IconNames()`.
- **Lens texture.** In `Pump`, on `t.lens_frame` copy the lens image into a second
  `GdkTexture` (`lens_texture_`): `CopyLensFrame` into a buffer of
  `LensFrameWidth() * LensFrameHeight() * 4` bytes, `GDK_MEMORY_R8G8B8A8_PREMULTIPLIED`,
  stride `LensFrameWidth() * 4`, and `queue_draw()`. Drop the texture when
  `HasLensFrame()` is false. The image is `LensFrameSide()` points square.
- **Drawing,** in `snapshot_vfunc` after the main frame and outside its placement transform,
  while `LensVisible()`:
  - `d = LensOuterDiameter()` (not `LensDiameter()`: the collar is part of the image) and the
    centre `(LensCenterX(), LensCenterY())`, both in window points.
  - Clip with `gtk_snapshot_push_rounded_clip` to a circle of diameter `d` about the centre,
    append `lens_texture_` in a `LensFrameSide()` square centred there, and pop. The image is
    transparent past the collar, so nothing outside the clip is lost.
  - A 1-point rim on that circle: `gtk_snapshot_append_border` with colour
    `rgba(26, 26, 26, 0.35)`.
  - The label under the circle: `"%g×  %s"` of `LensMagnification()` and `LensLabel()`
    ("2×  1:25,000 · osm kiawah"; just "2×" when the label is empty), 11-point medium, white
    on `rgba(0, 0, 0, 0.6)` with 4-point corners and 6 points of padding each side, its top
    4 points below the circle; above the circle instead when it would leave the widget.
    A `Pango::Layout` drawn with `gtk_snapshot_append_layout` after a rounded colour
    rectangle is enough.
- **Dragging the lens.** In the drag gesture's `drag-begin`, before the space-pan and
  `PointerDown` branches: if `LensHit(x, y)`, remember the grab offset from the lens centre,
  set the cursor to `grabbing`, and return without telling the host. `drag-update` then calls
  `MoveLens(x - grab_x, y - grab_y)` instead of `PointerDrag`; `drag-end` clears the grab
  instead of `PointerUp`. A click inside the lens therefore never reaches the map or an editor
  (MG-D3). Hit-testing is on the inner circle only; a press on the collar goes to the map.
- **Scrolling over the lens,** at the top of `OnScroll` when `LensHit(pointer_x_, pointer_y_)`:
  a wheel calls `StepLens(+1)` per notch rolled away from the user (the same `wheel_accum_`
  notch collection; `dy < 0` is away); a touchpad (`GDK_SCROLL_UNIT_SURFACE`) collects `-dy`
  and calls `StepLens` once per 40 points of travel, resetting the collection when a scroll
  gesture begins (`signal_scroll_begin`). Return true either way, so the map does not zoom.
- **Redraws.** The lens follows `Tick()`; no timer of its own. A `MoveLens` or `StepLens`
  shows on the next tick (`t.redraw` and then `t.lens_frame`).

Proof:
- `--catalog <CADRG catalog> --center 32.607,-80.08,50000 --run map.magnifier --shot lens.png`
  under Xvfb shows the lens at the window centre on the 1:250,000 LFC with the label
  "2×  1:250,000 · cadrg LFC", and the collar carrying the coastline into the map outside.
- The same with `--run map.group.osm` first: the lens shows Kiawah OSM at 1:25,000, and roads
  and the beach curve through the collar without a seam.
- By hand: Tools ▸ Magnifier and the toolbar toggle check and uncheck together; dragging the
  lens moves it, kept inside the window collar and all; panning and zooming the map under a
  still lens redraws it; the wheel over the lens steps 2× → 4× → 8× and the label follows; a
  click inside the lens does not select or edit anything; Map ▸ Options ▸ Magnifier "Same
  chart" makes the lens resample the main chart.

## Pippin pack builder (PB, `port/pack-builder-plan.md`)

PB1–PB4b are done and mac-proven: Tools ▸ Build Pippin Pack… builds a Pippin data pack (cut
`.mbtiles`, road graph from `.osm.pbf` with DTED/lidar heights, points, styles, `pippin.ini`,
`pack.json`, optional `.pippinpack` zip) from an area drawn on the map, and File ▸ Open Pippin
Pack… opens a pack as a session that replaces the base map, points, routing graph and rules
until Close Pippin Pack restores the user's. "PB3 as built" through "PB4b as built" in the plan
describe the behaviour; the mac shell is `PackBuilderWindow.swift` and the pack parts of
`MapWindowController.swift` and `AppDelegate.swift`.

Shared code that arrives with the sync and must build and test green on Linux first:

- New library `port/PackBuilder` → `fv_pack` (links `fv_fvkit`, `fv_routing`; `fv_json`,
  `fv_zlib` private), host tool `fvpackbuild`, tests `fv_pack_test`. Tests that read
  `testdata/` skip without it.
- `fv_deskkit` now links `fv_pack` **publicly** (`fv_desk_desk.h` holds a
  `pack::PackDefaults`), so every DeskKit consumer, `peregrine-gtk` and the shared
  `libperegrine_core` included, pulls in `fv_routing`. DeskKit gained
  `fv_desk_pack_builder.{h,cpp}` and `fv_desk_pack_session.{h,cpp}`; the session extracts a
  `.pippinpack` with `Enc`'s `ZipReader`.
- fvkit `Settings` gained an additive `Erase(key)`.
- Commands `tools.pack_builder` ("Build Pippin Pack…", Tools menu after Overlay Manager),
  `file.open_pack` and `file.close_pack` (File menu after the workspace items) come through
  the menu model. They stay disabled until the shell calls `EnablePackBuilder` and
  `EnablePackSession`.

What is left for the Linux session:

- **Data files renamed (2026-12-22).** `route-weights.json` is now `bike-weights-beach.json`,
  `route-weights-city.json` is `bike-weights-city.json` (the default), `peregrine-osm*.json` is
  `osm-bike-style*.json` and `kiawah-trails*.json` is `osm-beach-style*.json`. With
  `SetAppDataDir`, the route tool defaults to `pack-builder/bike-weights-city.json`.
- **Defaults directory.** `EnablePackBuilder(dir)` needs a folder holding `pippin.ini`,
  `bike-weights-city.json`, `fonts/DejaVuSans.ttf` and `fonts/LICENSE_DEJAVU` (sources:
  `port/apps/Pippin/pippin.ini`, `port/Routing/rules/bike-weights-city.json`,
  `port/apps/Pippin/fonts/`), and optionally `maki/` (`testdata/GeoSymbol/makiPng/`, only
  when present; never installed). In CMake, copy them to `${CMAKE_CURRENT_BINARY_DIR}/pack-builder`
  at build time and install them to `${PEREGRINE_GTK_DATADIR}/pack-builder`. `main.cpp`
  resolves the directory the way `UseInstalledData` finds `geotrans` (beside the installed
  app), falling back to `pack-builder/` beside the build-tree binary, and the window passes it
  explicitly: the GTK shell does not call `SetAppDataDir`, so `""` would not find it.
- **Enable both** in the map window constructor with the rest of the host set-up (after
  `LoadPackages`/`LoadToolConfig` where LX-PX added them): `EnablePackBuilder(dir)` and
  `EnablePackSession()`.
- **`pack_builder_window.{h,cpp}`** (mirror `PackBuilderWindow.swift`; the field list, labels
  and order are the mac window's). A non-modal `Gtk::Window` titled "Build Pippin Pack", or
  "Build Pippin Pack — kiawah.ppjob" with a leading `•` while `PackJobDirty()`:
  - Name; Area W/S/E/N spin buttons (6 decimals) with a **Draw on Map** toggle
    (`EditPackArea`) and "≈ N tiles" from `PackEstimatedTiles()`; Tiles, Roads with
    **Choose…**; the read-only Map styles line (PB15a below); Route rules and Tide table with
    Choose… and **Clear** (rules default below);
    Beach arcs check; Zooms min "to" max (empty = unset).
  - The **Elevation** check box and line (PB15b below) and the **Feature overlays** list
    (PB15a below).
  - The problems text (`PackProblems()`, warning colour) or, when there are none, the last
    `PackBuildSummary()`; under it the warnings (PB15b below); a progress bar with `PackBuildStep()` and **Cancel Build** while
    `PackBuildActive()`.
  - **Open Job…**, **Save Job…** (`.ppjob`), "Also make a .pippinpack" check, **Show in
    Files** (`Gtk::FileLauncher::open_containing_folder` on `PackBuildOutput()`),
    **Build…** and **Build and Open…**, both enabled only when not building and
    `PackProblems()` is empty. Build asks for the output folder with `Gtk::FileDialog::save`
    (initial name = the pack name, else "pack") and calls `StartPackBuild(path, zip)`.
  - Every setter returns an error string; show a non-empty one in an alert ("That value was
    not accepted", "Could not open the job", …, the mac titles). Commit a text field on
    `activate` and on focus-out, not per keystroke.
  - `Reload()` re-reads everything from the host, but never overwrites the entry that has
    focus (the mac fix: Open Job… and Draw on Map first end editing, then reload).
  - When a build that was running ends: failed → alert "The pack was not built" with the
    summary; succeeded after Build and Open → `OpenPack(PackBuildOutput())` through the map
    window. Track this from the previous `PackBuildActive()`, as the mac `wasBuilding` does.
  - Closing the window calls `ClosePackBuilder()` (leaves area editing; a running build
    continues) and drops the window; the next request makes a new one.
- **Settings tabs (PB8, additive).** The defaults directory also holds
  `pippin-ini.schema.json` (`port/apps/Pippin/`); without it the settings tabs are empty. Put
  the window's form on a `Gtk::Notebook`: a "Sources" page with everything above, then one page
  per `PackSettingsPageAt(i)` (title, built once; the schema fixes the pages and keys). Each
  page lists `PackSettingAt(page.id, j)`: label (180 px column), control by `kind` ("bool"
  check, "choice" drop-down from the `\n`-separated `choice_values`/`choice_labels`, otherwise
  an entry), `unit`, "(min–max)" when `has_min && has_max`, a small **Reset**
  (`ResetPackSetting`, sensitive only when `overridden`), and `help` dimmed beneath. An entry
  of an optional key with `set == false` shows "not set" as its placeholder. Commit with
  `SetPackSetting(key, text)` (checks send "true"/"false", drop-downs the choice value) and
  alert "That value was not accepted" on an error. A page with `available == false` shows its
  `note` in the warning colour and its controls insensitive. `Reload()` re-reads every value
  and rebuilds the drop-downs' lists (the routing profiles follow the job's rules file).
- **Tiles from `.osm.pbf` (PB9, additive).** The defaults directory also holds
  `config-peregrine.json` and `process-peregrine.lua` (`port/Osm/`). The Tiles chooser also
  accepts `*.osm.pbf`/`*.pbf`/`*.osm`; the estimate line is now `PackEstimateText()` (it says
  when tilemaker builds the tiles) in place of formatting `PackEstimatedTiles()`. The
  tilemaker program and its folder are not in this window: they are the user settings
  `osm_tiles.tilemaker` and `osm_tiles.tilemaker_dir`, edited on Map Options > OpenStreetMap
  (generic path rows, see the OSM tiles section), because catalog coverage needs them without
  the pack builder. tilemaker itself is not a build dependency; a missing one shows in
  `PackProblems()`.
- **Feature layers in a pack session (PB12b, additive).** The builder's PB12b layer rows and
  their accessors (`PackLayer*`, `AddPackLayerFile`, …) are gone, replaced by PB15a's overlay
  list below; the session part stands. In a pack session the core opens
  each `layers.files` entry read-only as an `fv.features` overlay in file order, hidden ones
  invisible, and Close Pippin Pack closes them and restores the previous overlay stack and
  current overlay; nothing in the shell does that. After a successful `OpenPack`, show a
  non-empty `PackSessionProblems()` in an alert "Some of the pack's layers were not opened".
  The feature form gains `FeatureFormViewOnly()`: when true, show every value as text (phone,
  URL and email keep their action button beside a non-editable entry), hide Revert, Cancel
  and Apply and label OK "Close". Shared code: fvkit `FeatureOverlay` gained an additive
  `SetReadOnly`/`read_only()`/`kReadOnlyLayerHint`; its gtests must pass on Linux.
- **Style and rules defaults (PB14a, additive).** Route rules has Choose… and **Clear** and is
  not required: an empty field builds with the file Peregrine ships, and the row shows
  `PackFieldDefault(field)` ("Peregrine default (bike-weights-city.json)") in place of the "—" an
  empty path row shows. The PB14a style rows are gone (PB15a below); `kPackStyleLight`/`Dark`
  stay as job fields for tests and opened jobs, with no row.
  `EnablePackBuilder(dir)` takes the default styles from `osm-styles/osm-bike-style.json` and
  `osm-styles/osm-bike-style-dark.json` in the folder **beside** `dir` (its parent), so the
  build tree needs `osm-styles/` next to its `pack-builder/` (copy `port/Osm/styles/` at build
  time, as for `pack-builder/`); the install already puts `osm-styles/` beside
  `pack-builder/` under `${PEREGRINE_GTK_DATADIR}`. `osm-bike-style-dark.json` is new in
  `port/Osm/styles/` (generated by `port/tools/make_peregrine_osm_dark_style.py`) and arrives
  with the sync. A saved `.ppjob` stores no path for an empty field.
- **Tides from NOAA (PB14b, additive).** Above the Tide table row, a "Tides" row with a
  **Tides from NOAA** check (`PackTidesNoaa`/`SetPackTidesNoaa`). Checked: hide the Tide table
  row and show a "Station" row with the station line `PackTideStationText()` ("Kiawah River
  Bridge (8667062), 5.8 km from the area's centre", "Finding the NOAA tide station…", or why
  there is none; warning colour when that text is one of `PackProblems()`, dimmed while
  `PackTideStationId()` is empty), then "ID" and an entry for `PackTideStation()` committed
  on activate/focus-out with `SetPackTideStation`; its placeholder is `PackTideStationId()`,
  or "nearest" before one is found. Unchecked: the Tide table row as before (the job keeps
  its file while the box is checked). `PackTideStationName()` is there for a shell that
  shows the name apart. The station lookup runs on a core thread and lands through
  `Tick()` (`pack_builder_changed`), so `Reload()` on that flag is all the shell does. The
  build fetches with libcurl: `fv_deskkit` links `fv_pack_curl` when CMake finds libcurl (the
  same `libcurl4-openssl-dev` as LX-WF); without it the check box still works but
  `PackProblems()` reports no network transport. Fetched tables and the station list are
  cached in `tides/` beside the catalog's `osm-tiles/`. `fvpackbuild` gains
  `--noaa-tides [STATION]` and `--tide-cache DIR`.
- **Pack from Peregrine's state (PB15a, replaces the Points list, the PB12b layer rows and the
  PB14a style rows).** The pack takes what Peregrine shows:
  - **Feature overlays** list on the Sources page, below Elevation: heading "Feature overlays"
    with the dimmed note "Layers keep their current style and the map's order; Points fill the
    pack's points file.". One row per `PackOverlayAt(i)` (`PackOverlayCount()`): the overlay
    `label` (with " (not open)" dimmed when `open` is false), the file name plus " (table)"
    dimmed with the path as tooltip, and a role drop-down in `HostPackRole` order: "Not in
    pack", "Layer, on at first", "Layer, off at first", "Points". Insensitive items: the two
    layer roles unless `can_layer`, Points unless `can_points` and no other row has role
    `kPackPoints` (the row's own role is always sensitive). Choosing calls
    `SetPackOverlayRole(row, role)`; false → alert "That role is not available". No Add button.
    Below the list a dimmed line: "Draw the area to list the overlays open over it." without
    an area, "No feature overlay open in Peregrine lies over the area." when the list is
    empty. The rows are the open `fv.features` layers from `.gpkg`/`.geojson`/`.json` and the
    `.fvpoints` point overlays whose extent meets the area, top of the stack first,
    refreshed every tick; then job entries whose overlay is not open.
  - **Map styles** line where the style rows were: `PackStylesText()` ("Light: Peregrine
    default (osm-bike-style.json) · Dark: …"), warning colour when it contains "(not found)".
    Light is the user setting `osm.style`, dark the new `osm.style_dark` on Map Options >
    OpenStreetMap ("Dark mode style", a generic path row from `OsmMapOptions()`; the map
    itself draws with it only in a pack session). A setting naming a missing file is a
    warning (PB15b below), not a problem; the build then takes the shipped style.
  - Building or saving a job takes the styles and, for each layer whose overlay is open, its
    name, its in-memory style (unsaved edits included) and its stack order into the job; the
    shell does nothing for this.
- **Elevation check box and warnings (PB15b, replaces the Elevation check list).** The
  `PackElevationCount`/`PackElevationAt`/`SetPackElevationUsed`/`AddPackElevationFolder`
  accessors and `HostPackSource` are gone, and with them the list and Add Folder….
  - After the Zooms row, an "Elevation" row with an **Include elevation in routes** check
    (`PackIncludeElevation`/`SetPackIncludeElevation`), tooltip "Give the route graph heights
    from every DTED and lidar source in the catalog over the area, lidar first, so routes can
    avoid hills.", and beneath it, dimmed, `PackElevationText()` ("Lidar and DTED cover 100% of
    the area", "DTED covers 62% of the area", "No elevation over the area", "Draw the area
    first"). Then the separator and the Feature overlays list, which takes the page's spare
    height.
  - The core measures the catalog's cover when the area changes and, until the user sets the
    check, turns it on exactly when some elevation covers the area; an opened job keeps its
    file's value. Building or saving takes every catalogued DTED and lidar source over the
    area into the job, or none with the check off; the shell does nothing for this.
  - **Warnings** under the problems text: `PackWarningAt(i)` for `i < PackWarningCount()`,
    one per line in the warning colour after a `dialog-warning-symbolic` icon, hidden while
    building or when there are none. They never make Build insensitive. Today they are the
    uncovered share ("38% of the area has no elevation; heights there are interpolated."),
    "No elevation covers the area; Include elevation in routes has no effect." and a missing
    light or dark map style.
- **Action fields in the options window (PB18).** `kFieldAction` (7) is a button labelled `label`,
  drawn beside the preceding field's controls (Map Options › OpenStreetMap: **Reload** after
  Style sheet); clicking calls `SetOptionValue(kind, page, key, "")` and alerts with a non-empty
  result. It has no value, never makes the page dirty, and Restore Defaults leaves it alone.
- **Extra point fields in Edit Point (PB16b).** A `.fvpoints` schema-4 document's extra
  fields arrive as ordinary feature-form fields after the six fixed ones (text, number, date,
  url, phone controls, titled by the field's label), so the GTK feature form needs no new
  host API. Check only that the Edit Point dialog and the attribute table lay out a field
  count other than six (scroll the form past ~10 rows) and that a cleared field applies as
  empty.
- **Map window `Pump`:** `t.pack_builder_requested && TakePackBuilderRequest()` → show or
  raise the builder (reloading it); `t.pack_builder_changed` → `Reload()` it if open;
  `t.open_pack_requested && TakeOpenPackRequest()` → a `Gtk::FileDialog::open` filtered to
  `*.pippinpack` and `pack.json` ("Open Pack"), then `OpenPack(path)`, alerting "Could not
  open the pack" with the error. A pack folder is chosen by its `pack.json`; that is the
  whole difference from the mac panel. `t.pack_session_changed` → `UpdateTitle()`.
- **Title.** GTK4's header bar has no subtitle; make the title widget a two-line box (title,
  and a dim "Pippin pack: <PackSessionName()>" shown only during a session), the counterpart
  of the mac window subtitle.
- **Dark appearance.** Call `SetDarkAppearance(dark)` at start and whenever it changes. Read
  the XDG desktop portal (`org.freedesktop.portal.Settings` `ReadOne("org.freedesktop.appearance",
  "color-scheme")`, 1 = prefer dark, and its `SettingChanged` signal) through Gio's D-Bus
  proxy; without a portal, fall back to `Gtk::Settings`'
  `gtk-application-prefer-dark-theme` and a `gtk-theme-name` ending in `-dark`. This stays in
  the shell.
- **Opening a pack from the command line.** `--open <path>` today always calls
  `OpenOverlayFile`; a pack (a `.pippinpack`, a `pack.json`, or a folder holding one) must
  go to `OpenPack` instead. The mac shell decides this in Swift (`AppDelegate.isPack`); by
  rule 5 add `DeskHost::IsPackPath(path)` to DeskKit with a gtest (additive; the mac shell
  adopts it later — say so in Ledger notes) and use it in `Application`.
- **Quit.** If `PackSessionName()` is not empty when the map window closes, `ClosePack()`
  first, so whatever DeskKit saves on quit is the user's own settings, catalog and camera.

Proof:
- `ctest` green, `fv_pack_test` and the `PackSession`/`HostPackBuilder`/`PackBuilderModel`
  DeskKit tests running (data tests skipped without `testdata/`).
- With `testdata/`: Tools ▸ Build Pippin Pack…, Open Job… on
  `port/apps/Pippin/packs/kiawah.ppjob` fills every field and shows 119 tiles; Build and
  Open… writes the pack (3725 nodes / 8638 arcs and 15 points in the summary) and opens it:
  the map shows the pack's tiles in its style at the home bounds with the points, and the
  title shows "Pippin pack: …". Close Pippin Pack restores the previous map and title.
- `--open <that pack>.pippinpack --shot pack.png` under Xvfb draws the same view; with the
  desktop in dark mode (or `GTK_THEME=Adwaita:dark` for the fallback) the dark style draws.
- By hand: Draw on Map draws, moves and resizes the area with the spin buttons following;
  Cancel Build stops a running build and leaves no partial folder; a job with no tiles file
  lists the problem and disables Build.

## OSM tiles in the catalog (PB13b–c, `port/pack-builder-plan.md` PB-D17–D19)

The catalog indexes `.osm.pbf` files (PB13a) and builds each one's `.mbtiles` with tilemaker
in the background (PB13b): after an uncancelled Generate Coverage, every OSM row whose tiles
are missing or stale is built into the pbf's folder, else `osm-tiles/` beside the catalog,
and each set that lands redraws the OSM group. The Lua profile and the tilemaker config are
user settings (PB13c); a set built with another one reads stale and is rebuilt. Everything
is in DeskKit; the mac shell's part is `updateJob` in `MapWindowController.swift` and
`askToRegenerate` in `OptionsWindow.swift`.

Shared code that arrives with the sync and must build and test green on Linux first:

- DeskKit `fv_desk_osm_tiles.{h,cpp}` (`OsmTileBuild`, `OsmTileBuildRun`), run through
  `pack::RunTilemaker`; fv_osm `SetOsmTileProfileNames`/`GetOsmTileProfileNames` beside
  `SetOsmTileCacheDir`. The `OsmTiles`, `OsmTileFiles`, `OsmTileBuildRun` and
  `OsmPbfCatalog` gtests; the ones that need `testdata/OSM` or tilemaker skip without them.
- The defaults directory from LX-PB (`config-peregrine.json`, `process-peregrine.lua`) is
  where the default files come from, so `EnablePackBuilder(dir)` must have run; without it a
  tile build ends at once with "tilemaker config not found".
- Map ▸ Options ▸ OpenStreetMap gains a "Tiles from .osm.pbf" section with four path fields
  through the generic options model: `osm_tiles.tilemaker` (the program; empty = $FV_TILEMAKER,
  then PATH), `osm_tiles.tilemaker_dir` (a folder; empty = $FV_TILEMAKER_DIR, then the
  program's folder), `osm_tiles.profile` (Tile profile, `*.lua`) and `osm_tiles.config` (Tile
  config, `*.json`; empty = the shipped file). Applying a new tilemaker starts the build of the
  sets a scan left missing or stale.

What is left for the Linux session:

- **Tile builds do not block the window.** A tile build is a background job like the
  catalog scan (`JobActive`, `JobFraction`, `JobText` "Building OSM tiles: kiawah (1 of 2)",
  `CancelJob`), but a us-south build takes many minutes. When `JobIsOsmTiles()`, close the
  catalog progress dialog if it is up and show the job in the status bar instead: a small
  progress bar, `JobText()`, and a **Cancel** button that calls `CancelJob()` (tilemaker is
  stopped and nothing is left behind). Refresh it on `t.job_changed`; hide it when
  `JobActive()` goes false. The catalog scan keeps its modal dialog. The finished build's
  summary arrives as an ordinary notice.
- **Path fields with a shipped default.** A path row whose `HostOptionsField::shipped_default`
  is true (today the two tile rows) gets a **Default** button that sets the field to ""
  (`SetOptionValue(kind, page, key, "")`), and its entry's placeholder reads "Default". Other
  path rows are unchanged. The flag comes from `MapOptionsSource::shipped_default_keys`; the
  shell never matches key names.
- **The regenerate question.** After a successful `ApplyOptions(kOptionsMap)`, if
  `TakeOsmTileFilesChange()` is true, ask "Regenerate the OpenStreetMap tile sets now?"
  ("Tile sets built with a different tilemaker profile or config are out of date. Later
  rebuilds them after the next coverage scan.") with **Yes** and **Later**. Yes calls
  `RegenerateOsmTiles()` (rescans the OSM sources, cancels a tile build already running with
  the old files, and starts the build); a non-empty result goes in an alert "The tile sets
  were not regenerated". Later does nothing. OK applies first, so ask before the window
  closes. `OsmTileProfile`/`OsmTileConfig` and `SetOsmTileProfile`/`SetOsmTileConfig` exist
  for a shell that sets the files elsewhere; they report the change the same way.

Proof:
- `ctest` green with the tests above.
- With `testdata/OSM/kiawah.osm.pbf` under a scan root and tilemaker installed: Generate
  Coverage, then the status bar shows "Building OSM tiles: kiawah (1 of 1)" while the map
  still pans; the OSM group draws when it finishes. Choose a copy of `process-peregrine.lua`
  under another name in Map Options, Apply, answer Yes: the set rebuilds and its `.mbtiles`
  metadata `fv_profile` is the new name. Cancel during a build leaves no `.mbtiles.partial`.

## Sublayer trees in the Layers panel (`port/coverage-overlay-plan.md`)

An overlay may offer a tree of check-box rows that the layer manager lists under its layer
(`app::Sublayers`). The first user is the shipped Python package `peregrine.coverage`
(`port/packages/coverage-overlay`): Raster ▸ CADRG ▸ GNC 1:5 M and so on, one row per
catalog series, each tile drawn as a rectangle, the file path as the hover tool tip.

Shared code that arrives with the sync and must build and test green on Linux first:
`app::SublayerNode`/`app::Sublayers` and `Overlay::AsSublayers` (fvkit), `OverlayHost::Series`
and `SublayersChanged`, `desk::SublayerRow`/`FlattenSublayers` and `LayerRow::sublayers`,
`Desk::SetSublayerShown`, the pyfvw `SublayerNode`, `host.series()` and
`host.sublayers_changed()` bindings; the `LayersTest.SublayerTree…` gtest and the
`coverage_overlay_pytest` ctest (it skips without `testdata/rpf` and `testdata/geotiff`).

What is left for the Linux session, in the Sources view of the Layers panel:

- Under a layer row, after its rule rows, list `DeskHost::SublayerCount(row)` rows. They come
  depth-first: `SublayerDepth(row, i)` is 0 for a top row and a row's children follow it at
  one more depth, so a `GtkTreeStore` is built by keeping the open ancestor per depth.
- Each row: a check box with three states from `SublayerShown(row, i)` (0 off, 1 mixed,
  2 on), `SublayerLabel` and, when not empty, `SublayerDetail` in the secondary colour.
  Rows with `SublayerHasChildren` are expandable and start expanded; remember a collapsed row
  across reloads by its label path under the layer.
- A click on the check box calls `SetSublayerShown(row, i, state != 2)` (a mixed or hidden row
  shows everything under it) and reloads the panel. Selecting a sublayer row makes its layer
  current (`SelectLayer(row)`); its right-click menu is the layer menu. Sublayer rows are not
  dragged and the Move buttons are disabled on them.
- The panel already reloads on `t.layers_changed`; an overlay's `SublayersChanged` moves the
  layers generation, so nothing else is needed.

Proof: with the coverage package staged in `build/packages`, `--run
overlay.toggle.peregrine.coverage.overlay --run overlay.layers --center 33.75,-84.39,2000000
--shot cov.png` shows the CADRG frame outlines over Atlanta and the Map Coverage layer
disclosing Raster ▸ CADRG ▸ GNC 1:5 M (22 files) …; unticking CADRG takes its outlines off and
turns Raster's box mixed; hovering a frame shows its `.ntf`/RPF path as the tool tip.

## Route Key and live drag (RE, `port/peregrine-route-editor-plan.md`)

The route editor gains a Route Key window (RE-D2, RE-D4) and replans a followed route live
while a waypoint is dragged (RE-D5). Everything is in DeskKit and RouteKit; the mac shell's
part is `RouteKeyWindow.swift` and `showRouteKey` in `MapWindowController.swift`.

Shared code that arrives with the sync and must build and test green on Linux first:
`RouteKeyModel` (`fv_desk_route_key.{h,cpp}`), `RoutePlanner::PlanLegsAround`/`SetAdjustments`,
`RouteEditSession::PollDrag`, `RouteKeyToggle` on `RouteEditor`, `Desk::PollRouteDrag`; the
`RouteKeyModel`, `DeskRouteKey`, `HostRouteKey`, `DeskRouteDrag`, `RouteLegSplice` and
`RouteDragReplan` gtests (the Kiawah ones skip without `testdata/OSM/kiawah.fvroad`).

What is left for the Linux session:

- **Live drag needs nothing.** `DeskHost::Tick` polls the dragged route's leg query and
  sets `redraw` when the preview changes; the GTK tick callback already runs every frame.
  Escape during a drag goes through `KeyDown` like any editor key and restores the route.
- **Toolbar toggle.** The route editor's tools end with "Route Key" (icon `route_key`, a
  checkable `editor.tool.*` command); the same toggle is `route.key` under View. Map the icon
  name in the GTK icon table. On `t.route_key_requested && TakeRouteKeyRequest()` show the
  window; on `t.route_key_hide_requested && TakeRouteKeyHideRequest()` hide it. Report the
  state with `SetRouteKeyShown(bool)` on show and on close, so the toggle shows checked.
- **Route Key window** (a non-modal utility window kept above the map), driven only by the
  `RouteKey*` accessors. While it is up, call `RouteKeyGeneration()` each tick and rebuild
  only when it changes. Top: "Color by:" Plain · Slope · Path type (`RouteKeyColoring`/
  `SetRouteKeyColoring`); Slope insensitive with `RouteKeySlopeReason()` as its tool tip and
  a caption when `RouteKeySlopeEnabled()` is false. With Slope chosen, a legend from
  `RouteKeySlopeStopCount/Grade/Color` (alpha 0 is level ground: the route's own colour).
  Then one expander per group (`RouteKeyGroupTitle`, `RouteKeyGroupSubtitle`), each row:
  an adjusted dot (`RouteKeyRowAdjusted`), a swatch when `RouteKeyRowHasSwatch` and colouring
  is Path type, label, detail and sentence, and a discrete `GtkScale` over
  `RouteKeyRowStopCount` stops (value `RouteKeyRowStop`, a mark at `RouteKeyRowDefaultStop`,
  the current `RouteKeyRowStopWord` beside it) that calls `SetRouteKeyStop` on release;
  locked rows insensitive with `RouteKeyRowLockReason`. "Reset all" (`ResetRouteKey`)
  sensitive when `RouteKeyAdjusted()`. Any non-empty string these setters return goes in a
  caption. With no route (`RouteKeyHasRoute()` false): "Select or edit a route to see its key."
- **Build Pippin Pack window.** A read-only "Route key" row after "Route rules" shows
  `DeskHost::PackRulesAdjustmentText()` ("Route weights: as shipped" or "adjusted for …"),
  set in the same refresh as the styles line. The build itself writes the adjusted rules; the
  shell does nothing else.

Proof: `ctest` green with the tests above. With `routing.graph` on `kiawah.fvroad`, a
three-waypoint route followed by bicycle: tune a weight in the Route Key window and the route
on screen replans; switch Color by to Path type and Slope (or see Slope disabled with its
reason); drag the middle waypoint and the route follows the roads while dragging; Escape
mid-drag puts it back.

## Map Info and Get Info (MI, `port/map-info-plan.md`)

A right click on the map opens a menu composed by DeskKit (`DeskHost::OpenMapMenu`): one
section per overlay under the point with its own commands and **Edit <Item>…**, then a last
section with one Get Info entry per source that has something at the point (MI-D8–D15).
Sources are the overlays with an item there (topmost first), then **Road Network** (only when
the route planner already has a graph loaded and a road is within the tolerance), then the base
map, named for the selected map type ("OpenStreetMap", "Raster"…). One source gives a single
item "<Name> Info…"; two or more give a **Get Info** submenu with one "<Name>…" per source;
two sources with the same name add " – <layer>". The base map's sheet has Location, the
features drawn under the cursor, topmost first, with every tile tag, and the catalogued map
frames with their file's own header metadata. The Road Network sheet is titled with the road's
name and lists its arc in both directions and the graph file. All of it is built in the core (`fv_desk_map_info.{h,cpp}`, `fv_road_info.{h,cpp}`,
`FormatFactories::describe_frame` and the per-format readers). The GTK shell has neither the
right-click menu nor a Get Info window yet.

Shared code that arrives with the sync and must build and test green on Linux first:
`AppendGetInfo`, `MapInfoSheet`, `VectorBaseMap::FeaturesAt`, `AppendRoadArcRows`, `DescribeCadrgFrame`,
`DescribeGeoTiffFrame`, `DescribeDtedFrame`, `DescribeTilePackFrame`, `DescribeOsmFrame`,
`MbtilesFile::MetadataKeys`; the `MapInfoSheet.*`, `VectorBaseMap.FeaturesAt*`,
`MapInfoRoadRows.*`, `MapMenuTest.*`, `AppendGetInfo.*`, `DeskHostStub.TheBaseMapAlone*`, `DeskHostStub.ALoadedRoadGraph*`, `FrameMetadata*` and `OsmFormat.DescribeFrame*` gtests (the testdata ones
skip without `FVW_TESTDATA_DIR`). The DTED and CADRG readers are fixed-offset reads in
standard C++, and the GeoTIFF reader uses the libtiff helpers already in `geotiff_dem.cpp`, so
no new package is needed.

What is left for the Linux session:

- **Map context menu.** A `Gtk::GestureClick` on the map canvas for `GDK_BUTTON_SECONDARY`
  (and a long press on touch) calls `DeskHost::OpenMapMenu(x, y)` in points; 0 entries opens
  nothing. Build a `Gio::Menu` from `MapMenuEntryAt(i)` as the mac does
  (`MapCanvasView.menu(for:)`): entries are flattened in preorder and `depth` says which
  submenu holds them; `kMenuSeparator` starts a new section (never a leading or doubled one);
  `kMenuSubmenu` opens a submenu (the Get Info submenu is one, at depth 1). Each item is a `win.map-menu-entry` action with the index as
  its target, insensitive when `MapMenuEntryEnabled(i)` is false, a check when
  `MapMenuEntryChecked(i)`; activating it calls `RunMapMenuEntry(i)`. Show it in a
  `Gtk::PopoverMenu` pointed at the click. Build the menu at the click, not on hover: every
  Get Info sheet is captured when the menu opens.
- **Get Info window** (non-modal utility window, one instance, raised and reloaded when another
  Get Info arrives). On `t.info_requested && TakeItemInfoRequest()` in the tick handler, read
  `ItemInfoTitle()` and rows `0..ItemInfoCount()-1` (`ItemInfoSection`, `ItemInfoKey`,
  `ItemInfoValue`); a row whose section differs from the one before starts a new section.
  Lay it out as `ItemInfoWindow.swift` does: a scrolled two-column grid, a bold heading row per
  section spanning both columns, keys dim, values wrapping and selectable; about 420×380 at
  first, resizable. A base-map sheet over a dense spot runs to a few hundred rows, so the
  window scrolls and never sizes itself to its content.

Proof: `ctest` green with the tests above. On `kiawah.mbtiles` with nothing else there,
right-click a road: the menu ends in "OpenStreetMap Info…", whose sheet has Location, the road
and the fills under it, topmost first, and a "Map frame: kiawah.mbtiles" section with the tile
set's metadata and provenance, and no road-network rows. Right-click a range ring: Get Info ▸
the ring overlay's entry, then OpenStreetMap…; each opens its own sheet. With a route open and its graph loaded,
right-click on a road: Get Info ▸ the route's entry, named for the route (if on the route), Road Network…, OpenStreetMap…; the
Road Network sheet is titled with the road's name. On CADRG and DTED,
the frame sections show the RPF header and the UHL/DSI/ACC fields.

## Sessions

| | Session | Proof |
|---|---|---|
| LX1 | **Linux CI baseline** — clean configure/build/`ctest` on GCC; confirm the geotrans forced include; fix what breaks (rules above) | suite green on Linux; skip count recorded in the PR |
| LX2 | **GTK skeleton** (DK4 on Linux) — `Gtk::Application`, window, map widget on `DeskHost`, status bar, pan/wheel/pinch/Page Up/Down, `--catalog`/`--center`/`--shot` | `--shot` under Xvfb writes a PNG; empty catalog shows the empty-state status |
| LX3 | **Generated menus** (DK7) — `Gio::Menu` from the menu model, actions bound to DeskKit commands, Ctrl shortcuts; any Swift-shaped leak in DeskKit fixed additively | every command reachable; menu rebuilds on catalog change |
| LX-PX | **Plugin parity on GTK** — package icons from absolute paths, editor keys, options choice check, shipped packages directory (section above) | rangerings-c icons in the toolbar; analysis-py edits and undoes; `--shot` with `--run overlay.toggle.peregrine.osm.overlay` draws OSM over the base map |
| LX-PY | **Python bridge in the .deb** — install `libperegrine_python` beside the core, libpython from shlibdeps (§ Plugin overlay parity) | an installed `.deb` lists `peregrine.coverage` as loaded, not unavailable; `dpkg -I` shows a `libpython3.x` dependency and no build-tree path |
| LX-OS | **Ownship on GTK** — Ownship window, Feed dialog (`kOptionsFeed`), moving map editor icons (section above) | `kiawah_cycle.gpx` opens on its last fix with its trail; scrub, play at 10×; a live UDP feed moves the ship and Apply restarts only that map |
| LX-WF | **Web feature layers on GTK** — `LoadPackages` (shared with LX-PX), libcurl in apt/CI/.deb, Add Web Layer window (section above) | NWS warnings listed and drawn over Charleston; GeoMet snowfall styled by class; FAA airspace opens; a saved workspace reopens its web layer |
| LX-MG | **Magnifier on GTK** — lens texture, circular clip with rim and label, drag and scroll routed to the lens, toolbar icon (section above) | `--shot` with `--run map.magnifier` over CADRG and Kiawah OSM shows the lens and its collar; dragging, panning underneath and 2×/4×/8× scroll stepping checked by hand |
| LX-PB | **Pippin pack builder on GTK** — defaults directory, Build Pippin Pack window (feature overlay roles, map styles line, elevation check box and warnings), Open/Close Pippin Pack, title, dark appearance, `IsPackPath` for `--open` (section above) | Kiawah job builds and opens as a session through the window; an open layer set to "Layer, on at first" draws in the pack with its current style; `--open` a `.pippinpack` `--shot` draws it, dark style in dark mode; Close restores the map |
| LX-SL | **Sublayer trees on GTK** — tri-state sublayer rows under a layer in the Sources view (section above) | the coverage package's tree under Map Coverage; unticking a product hides its tiles and makes its parent mixed; hover shows a file path |
| LX-OT | **OSM tile builds on GTK** — tile build progress and Cancel in the status bar (not the modal catalog dialog), Default on the path rows flagged `shipped_default`, the regenerate question after Map Options (section above) | Generate Coverage over Kiawah's pbf builds its tiles while the map stays usable; a new profile with Yes rebuilds and records it in `fv_profile`; Cancel leaves nothing |
| LX-RE | **Route Key on GTK** — Route Key window over the `RouteKey*` accessors, the editor's Route Key toggle and View ▸ Route Key, colour-by and slope legend; live drag needs nothing beyond Tick (section above) | on Kiawah, tuning a weight replans the route on screen; switching colouring recolours it; dragging a waypoint of a followed route follows the roads live; Escape restores it |
| LX-MI | **Map Info and Get Info on GTK**: right-click map menu from `OpenMapMenu`, Get Info window over the `ItemInfo*` accessors (section above) | Get Info on a range ring; OpenStreetMap Info… on Kiawah lists the road, its fills and the tile set's frame; CADRG and DTED frames show their headers; with a loaded graph, Get Info ▸ shows Road Network between the overlays and the base map |
| LX4+ | Track the mac side: dialogs (DK5), options pages (DK6), panels (DK8), moving map (DK9), each after the mac session has landed the DeskKit part | same proof as the DK row |

LX2 and LX3 can start now; LX4 rows wait for the DeskKit side of the matching DK session to
reach Peregrine.
