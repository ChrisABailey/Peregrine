<!-- SPDX-License-Identifier: LGPL-3.0-or-later
     Copyright (C) 2026 Chris Bailey
     Part of Peregrine, a cross-platform port of FalconView(tm).
     See COPYING.LESSER and NOTICE.md for the full licensing picture. -->

# Magnifier — a lens over the Peregrine map

**Status: APPROVED, 2026-11-19.** MG-D1 to MG-D6 decided by Chris the same day.

## Goal

A circular lens the user drags over the map. Inside it the map and every overlay are drawn
again, centred on the geographic point under the lens centre, at a finer scale (2×, 4× or 8×).
It is a second render, never a magnified copy of the screen's pixels. The lens stays where it
was left in the window and redraws whenever the map does. A later iteration adds a collar that
blends the main map into the lens so it reads as glass.

## Decisions

- **MG-D1 Chart.** By default the lens draws the product nearest the lens scale from the
  current map group's candidates at the lens centre (1:1M main at 2× → the 1:500k chart).
  The Map options page "Magnifier" holds `magnifier.chart` (next finer, default | same chart)
  and `magnifier.zoom` (the starting 2×/4×/8×); `same` keeps the main view's product and
  resamples it. Vector groups (OSM, ENC, DNC) redraw at the lens scale either way.
- **MG-D2 Symbols.** Normal pixel size inside the lens: a true redraw, so the lens shows
  detail and labels the main view decluttered away.
- **MG-D3 Input.** Wheel or trackpad scroll over the lens steps 2× → 4× → 8×; a drag that
  starts inside the lens moves it. No other click goes through the lens.
- **MG-D4 Placement.** One lens, diameter 20% of the shorter window side, anchored in window
  points (it does not follow the chart when the map pans). The whole circle stays inside the
  window. First shown at the window centre.
- **MG-D5 Scope.** Core in ViewKit/DeskKit (additive APIs), the mac shell here, the GTK side
  as an LX brief in `linux-plan.md`.
- **MG-D6 Inset projections.** Overlays remember the projection they last drew with and
  hit-test clicks through it. The lens draws with `MapProjection::SetInset(true)`; every
  overlay that records its last projection skips an inset one. The plugin ABI gains
  `fv_view.flags` with `FV_VIEW_INSET` (API 2.1, `struct_size`-guarded).

## Design

**ViewKit `fv_view_lens.{h,cpp}`.** `view::Lens` is UI-thread state: visible, centre (points),
magnification, chart mode, and a generation bumped on every change. Pure geometry from the main
viewport: `Diameter`, the clamped `Center`, `Hit`, and `ViewFor`, the lens viewport:
`main.GeoAt(centre)` at `main.ScaleDenom() / magnification`, same rotation, projection and
limits, over a square surface of `Diameter * (1 + 2 * kRenderMargin)` points. The margin
(0.15 per side) gives the collar real lens pixels outside the circle. `LensProduct` picks the
product for MG-D1.

**Desk** owns the `Lens` beside the `MapView`. `map.magnifier` (⌥⌘M, checkable, Tools menu and
toolbar icon `magnifier`) toggles it; the Magnifier options page sets its chart and starting
magnification at load and on Apply.

**DeskHost** gets a second `RenderScheduler` for the lens, with its own `BaseMapRenderer` and
catalog connection, so a lens render runs beside the main one. `Tick` requests a lens frame
when the lens viewport, its product, the overlay epoch, the map style, the symbol scale or the
catalog changed. A lens render is abandoned only for an overlay edit or the host's
destruction, never for a newer lens position, so a drag shows frames at the render rate
instead of none. The overlay pass shares `stack_mu` with the main worker; the two take turns.
`LensFrame*` accessors mirror the main frame's; `LensLabel` gives "1:250,000 · cadrg TPC" for
the rim.

**Shell (MG2).** `MapCanvasView` keeps a circular, clipped `lensLayer` over the frame layer,
holding the lens frame centred at the current lens centre, with a rim and a label layer
("2×  1:25,000 · osm kiawah") below the circle. A press inside the lens (`LensHit`) drags it
(`MoveLens`, keeping the grab offset); a wheel notch or 40 points of trackpad travel over the
lens calls `StepLens`.

## Steps

| Step | What | Done when |
|---|---|---|
| MG1 | Inset projection flag and overlay guards; `view::Lens`; Desk owns it; DeskHost lens worker and API | ViewKit and DeskKit tests green: geometry, product choice, lens frame size, redraw on view change, overlay hit-testing unaffected |
| MG2 | Peregrine mac: Tools ▸ Magnifier (checkable) and toolbar button, lens drawing, drag and scroll, the Magnifier options page | `--shot` with the lens over CADRG (JNC 1:2M → LFC at 1:1M) and over OSM (Kiawah 1:50k → 1:25k) done 2026-11-19; dragging, panning underneath and scroll stepping checked by hand by Chris 2026-11-19 |
| MG3 | LX brief in `linux-plan.md`; ledger row | brief written 2026-11-19 (`linux-plan.md` § Magnifier, session LX-MG) |
| MG4 | Collar: a ring blending the main frame into the lens frame, radially warped | `--shot` over CADRG (LFC 1:500k, lens 1:250k) and Kiawah OSM (1:50k → 1:25k) done 2026-11-19; hand check by Chris pending |

**Collar (MG4).** `view::ComposeCollar` composes the collar into the lens frame in core, so
both shells only clip it to a circle `LensOuterDiameter()` wide (the diameter plus 15% each
side, which is exactly `LensFrameSide`). Across the collar a cubic Hermite maps collar radius
r ∈ [R, R+W] to window distance ρ from R/M (slope 1/M) to R+W (slope 1): geometrically
continuous at both edges. The lens frame is used while ρ is inside its margin and fades into
the main frame (sampled through the inverse of `Placement()`) before the margin ends. Where
the warp compresses, up to 8 radial taps per pixel stop aliasing. DeskHost recomposes on a
new lens or main frame, a placement change or a lens move, and reports it as
`HostTick::lens_frame`. The circle and collar together are kept inside the window; hit-testing
stays on the inner circle.

## Risks

- Overlays with draw-time side effects other than the projection (a feature count, label
  placement caches) see the lens draw as one more draw. Guard each one found under MG-D6.
- A second base renderer doubles raster and tile caches; the lens surface is small, but an
  OSM or ENC engine opens its own sources.
- While the main view pans, the lens frame lags the pan by one lens render.
