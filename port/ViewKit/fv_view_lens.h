// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_view_lens.h — the magnifier: a circular inset that redraws the map at a
/// finer scale about the position under its centre (port/magnifier-plan.md).
///
/// `Lens` is UI-thread state. Its geometry is derived from the main viewport
/// on every call, so a resize or pan needs no notification: the centre is held
/// in window points and clamped so the whole circle stays on the surface.
#pragma once

#include <cstdint>
#include <vector>

#include "fv_view_ladder.h"
#include "fv_view_map_view.h"
#include "fv_view_viewport.h"

namespace fv {
namespace view {

/// Which product the lens draws.
enum class LensChart {
  kFiner = 0,  ///< the candidate nearest the lens scale (the next finer chart)
  kSame = 1,   ///< the main view's product, resampled
};

class Lens {
 public:
  /// Lens diameter as a fraction of the main surface's shorter side.
  static constexpr double kDiameterFraction = 0.2;
  /// Extra lens surface rendered on each side of the circle, as a fraction of
  /// the diameter; the collar blends from it.
  static constexpr double kRenderMargin = 0.15;
  /// Width of the collar outside the circle, as a fraction of the diameter.
  /// Equal to the render margin, so lens and collar fill the lens frame.
  static constexpr double kCollarFraction = kRenderMargin;

  bool Visible() const { return visible_; }
  /// Showing a lens that was never placed puts it at the surface centre.
  void SetVisible(bool visible);

  double Magnification() const { return magnification_; }
  /// Snaps to the nearest of 2, 4 and 8.
  void SetMagnification(double m);
  /// One step through 2, 4, 8; `direction` > 0 magnifies more. False at either end.
  bool StepMagnification(int direction);

  LensChart Chart() const { return chart_; }
  void SetChart(LensChart chart);

  /// Bumped on every change of visibility, position, magnification or chart.
  uint64_t Generation() const { return generation_; }

  /// The circle's diameter over `main`, in points; 0 without a surface.
  double Diameter(const Viewport& main) const;
  /// The collar's outer radius over `main`, in points: the circle's radius plus the collar.
  double OuterRadius(const Viewport& main) const;
  /// The circle's centre over `main`, in points, clamped to keep the circle
  /// and its collar on the surface.
  PointF Center(const Viewport& main) const;
  /// Moves the centre to `p` (clamped when read).
  void MoveTo(const PointF& p);
  /// True when `p` is inside the circle.
  bool Hit(const Viewport& main, const PointF& p) const;

  /// Side of the square lens surface, in points: the diameter plus the margins.
  double RenderSide(const Viewport& main) const;
  /// The lens viewport: the position under the centre at `main`'s scale over
  /// the magnification, same projection, limits and pixel pitch, over a
  /// `RenderSide` square. A renderer marks a copy of its projection inset
  /// before drawing overlays. Without a surface on `main`, `main` itself.
  Viewport ViewFor(const Viewport& main) const;

 private:
  bool visible_ = false;
  bool placed_ = false;
  PointF center_;
  double magnification_ = 2.0;
  LensChart chart_ = LensChart::kFiner;
  uint64_t generation_ = 0;
};

/// The product the lens draws at 1:`lens_denom`. kFiner: the candidate nearest
/// by ratio, ties to the finer, falling back to `main_product` when there are
/// none. kSame: `main_product`. Null when there is nothing to draw.
const LadderProduct* LensProduct(LensChart chart, double lens_denom,
                                 const LadderProduct* main_product,
                                 const std::vector<LadderProduct>& candidates);

/// A read-only RGBA8 premultiplied image.
struct ImageRef {
  const uint8_t* pixels = nullptr;
  int width = 0;   ///< pixels
  int height = 0;  ///< pixels
  int stride = 0;  ///< bytes per row
};

/// What `ComposeCollar` blends: the lens frame centred on the lens and the main
/// frame as it is shown in the window.
struct CollarInput {
  ImageRef lens;              ///< the lens frame, `lens_side` points square
  double lens_side = 0;       ///< points
  ImageRef main;              ///< the main frame; may be empty
  double main_scale = 1;      ///< main frame pixels per point
  Affine main_placement;      ///< main frame points to window points
  PointF center;              ///< lens centre, window points
  double radius = 0;          ///< circle radius, points
  double collar = 0;          ///< collar width, points
  double magnification = 2;
};

/// The lens frame with its collar, the same size as `in.lens`. Inside the
/// circle it is the lens frame; past the collar it is transparent. Across the
/// collar a radial warp carries the lens scale out to the main scale, so the
/// map is continuous from the lens to the window, and the lens frame fades
/// into the main frame before its margin runs out. False when `in.lens` is empty.
bool ComposeCollar(const CollarInput& in, std::vector<uint8_t>* out);

}  // namespace view
}  // namespace fv
