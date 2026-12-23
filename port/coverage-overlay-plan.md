<!-- SPDX-License-Identifier: LGPL-3.0-or-later
     Copyright (C) 2026 Chris Bailey
     Part of Peregrine, a cross-platform port of FalconView(tm).
     See COPYING.LESSER and NOTICE.md for the full licensing picture. -->

# Map coverage overlay (CV)

Asked for by Chris 2026-12-13: a plugin overlay, written in Python, loosely after FalconView's
coverage overlay. It draws the area of every catalogued map file, lists the map data as a
tree of map type and scale in the Layers panel with a check box per row, and shows the path
of the file under the cursor.

## Decisions (taken in the session, for Chris to confirm)

| # | Question | Decision |
|---|---|---|
| CV-D1 | How a plugin puts a tree in the Layers panel | A new optional capability, `app::Sublayers` (`Overlay::AsSublayers`): the overlay returns a tree of `SublayerNode {id, label, detail, shown, children}` and receives `SetSublayersShown(leaf ids, shown)`. Generic, not coverage-specific; Python gets it by defining `sublayers()`. Feature-layer style rules stay a separate list. |
| CV-D2 | Who decides a parent row's state | DeskKit, from the leaves (off, mixed, on); a click on a parent passes every leaf under it in one call. The overlay only keeps leaf state. |
| CV-D3 | Tree shape | Map type ▸ product ▸ series (Raster ▸ CADRG ▸ GNC 1:5 M); a map type with one product (OpenStreetMap, ENC) lists its series directly. Series coarse to fine. The `-shaded` formats are listed under Elevation as their own products. |
| CV-D4 | Where the series come from | A new host service, `OverlayHost::Series()` (`host.series()`), beside `Coverage()`. Leaves are keyed by format and display name, so a rescan keeps what was hidden. |
| CV-D5 | Overlay kind | `static`, with a Python editor: toolbar button, palette Show All / Hide All / Fill Tiles / Refresh. No tile selection (Chris 2026-12-13: nothing acted on it). Hover tool tips and Get Info work without the editor, as for every overlay (PX-D2). |
| CV-D6 | Defaults | Every series shown, outlines only (2 px with a light casing, scaled by the display scale), fill off. Hidden series are not remembered across launches. |
| CV-D7 | Series without files | Left out of the tree and the drawing. The catalog keeps a `map_series` row after its last file is removed (a deleted `.osm.pbf`, a removed source); since 2026-12-13 `Catalog::Scan` and `RemoveDataSource` delete them, so this only matters for a catalog not rescanned since. |

## As built (2026-12-13)

- fvkit: `SublayerNode`/`Sublayers` in `app/capabilities.h`, `AsSublayers` in `overlay.h`;
  `OverlayHost::Series` and `SublayersChanged` (default no-ops), implemented by the Desk host
  and `ManagerHost`.
- DeskKit: `SublayerRow`, `FlattenSublayers` and `LayerRow::sublayers` (`fv_desk_layers`),
  `Desk::SetSublayerShown`, `DeskHost::Sublayer*` accessors. gtest
  `LayersTest.SublayerTreeIsListedFlatWithParentStateFromItsLeaves`.
- pyfvw: `app.SublayerNode`, the `sublayers`/`set_sublayers_shown` trampoline,
  `host.series()`, `host.sublayers_changed()`.
- Peregrine mac: `LayersPanel.swift` lists the tree under the layer in the Sources view with
  tri-state check boxes.
- Package `port/packages/coverage-overlay` (`peregrine.coverage`), staged in
  `build/packages`; `coverage_overlay_pytest` (5 tests over `testdata/rpf` and
  `testdata/geotiff`).
- Linux: brief and session row LX-SL in `port/linux-plan.md`.

## Open

- Not checked by hand in the running app: hover tool tip, the editor palette, the context menu
  (Hide / Show Only this series). `--shot` checked the drawing and the tree.
- No C ABI (`library` plugins) for sublayers; add to `fv_overlay_class` when a C plugin needs it.
- Large catalogs: at most 20,000 tiles are drawn per frame, coarse series first.
