// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_view_lens.h"

#include <algorithm>
#include <cmath>

namespace fv {
namespace view {

namespace {

constexpr double kSteps[] = {2.0, 4.0, 8.0};
constexpr int kStepCount = 3;

int StepIndex(double m) {
  int best = 0;
  for (int i = 1; i < kStepCount; ++i)
    if (std::fabs(std::log(m / kSteps[i])) < std::fabs(std::log(m / kSteps[best]))) best = i;
  return best;
}

}  // namespace

void Lens::SetVisible(bool visible) {
  if (visible == visible_) return;
  visible_ = visible;
  ++generation_;
}

void Lens::SetMagnification(double m) {
  if (!(m > 0)) return;
  const double snapped = kSteps[StepIndex(m)];
  if (snapped == magnification_) return;
  magnification_ = snapped;
  ++generation_;
}

bool Lens::StepMagnification(int direction) {
  if (direction == 0) return false;
  const int i = StepIndex(magnification_) + (direction > 0 ? 1 : -1);
  if (i < 0 || i >= kStepCount) return false;
  magnification_ = kSteps[i];
  ++generation_;
  return true;
}

void Lens::SetChart(LensChart chart) {
  if (chart == chart_) return;
  chart_ = chart;
  ++generation_;
}

double Lens::Diameter(const Viewport& main) const {
  if (!main.HasSurface()) return 0.0;
  return kDiameterFraction * std::min(main.WidthPt(), main.HeightPt());
}

double Lens::OuterRadius(const Viewport& main) const {
  return Diameter(main) * (0.5 + kCollarFraction);
}

PointF Lens::Center(const Viewport& main) const {
  if (!main.HasSurface()) return center_;
  const PointF c = placed_ ? center_ : main.SurfaceCenter();
  const double r = OuterRadius(main);
  return PointF{std::clamp(c.x, r, std::max(r, main.WidthPt() - r)),
                std::clamp(c.y, r, std::max(r, main.HeightPt() - r))};
}

void Lens::MoveTo(const PointF& p) {
  if (placed_ && p.x == center_.x && p.y == center_.y) return;
  center_ = p;
  placed_ = true;
  ++generation_;
}

bool Lens::Hit(const Viewport& main, const PointF& p) const {
  if (!main.HasSurface()) return false;
  const PointF c = Center(main);
  const double r = Diameter(main) / 2.0;
  return std::hypot(p.x - c.x, p.y - c.y) <= r;
}

double Lens::RenderSide(const Viewport& main) const {
  return Diameter(main) * (1.0 + 2.0 * kRenderMargin);
}

Viewport Lens::ViewFor(const Viewport& main) const {
  if (!main.HasSurface()) return main;
  const PointF c = Center(main);
  const PointF mid = main.SurfaceCenter();
  // A pan rather than a recentre, so Lambert's convergence turns the lens the
  // way the chart is turned at that point.
  const Viewport there = main.Panned(mid.x - c.x, mid.y - c.y);
  const double side = RenderSide(main);
  Viewport v = there.WithCamera(there.Center(), main.ScaleDenom() / magnification_, there.Rotation())
                   .WithSurface(side, side, main.DisplayScale(), main.MmPerPoint());
  return v;
}

const LadderProduct* LensProduct(LensChart chart, double lens_denom,
                                 const LadderProduct* main_product,
                                 const std::vector<LadderProduct>& candidates) {
  if (chart == LensChart::kSame || candidates.empty()) return main_product;
  // No current product: NearestProduct then breaks ties toward the finer scale.
  return NearestProduct(lens_denom, nullptr, candidates);
}

namespace {

/// Bilinear sample of a premultiplied image at (x, y) in pixel-centre
/// coordinates; false (and `out` untouched) outside the image.
bool Sample(const ImageRef& im, double x, double y, double out[4]) {
  if (im.pixels == nullptr || im.width < 2 || im.height < 2) return false;
  const double fx = x - 0.5, fy = y - 0.5;
  if (!(fx >= 0 && fy >= 0 && fx <= im.width - 1 && fy <= im.height - 1)) return false;
  const int x0 = std::min(static_cast<int>(fx), im.width - 2);
  const int y0 = std::min(static_cast<int>(fy), im.height - 2);
  const double tx = fx - x0, ty = fy - y0;
  const uint8_t* r0 = im.pixels + static_cast<size_t>(y0) * im.stride + x0 * 4;
  const uint8_t* r1 = r0 + im.stride;
  for (int k = 0; k < 4; ++k) {
    const double top = r0[k] + (r0[k + 4] - r0[k]) * tx;
    const double bottom = r1[k] + (r1[k + 4] - r1[k]) * tx;
    out[k] = top + (bottom - top) * ty;
  }
  return true;
}

bool Invert(const Affine& m, Affine* out) {
  const double det = m.a * m.d - m.b * m.c;
  if (!(std::fabs(det) > 1e-12)) return false;
  out->a = m.d / det;
  out->b = -m.b / det;
  out->c = -m.c / det;
  out->d = m.a / det;
  out->tx = -(out->a * m.tx + out->c * m.ty);
  out->ty = -(out->b * m.tx + out->d * m.ty);
  return true;
}

double SmoothStep(double e0, double e1, double x) {
  if (!(e1 > e0)) return x < e0 ? 0.0 : 1.0;
  const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}

}  // namespace

bool ComposeCollar(const CollarInput& in, std::vector<uint8_t>* out) {
  const ImageRef& lens = in.lens;
  if (lens.pixels == nullptr || lens.width <= 0 || lens.height <= 0 || !(in.lens_side > 0))
    return false;
  const int w = lens.width, h = lens.height;
  out->assign(static_cast<size_t>(w) * h * 4, 0);
  const double sx = w / in.lens_side, sy = h / in.lens_side;  // lens pixels per point
  const double half = in.lens_side / 2.0;
  const double R = in.radius, W = in.collar, M = in.magnification;
  Affine to_main;
  const bool have_main = in.main.pixels != nullptr && Invert(in.main_placement, &to_main);
  // Window distance from the centre the lens frame still covers, less a pixel
  // for the bilinear footprint.
  const double lens_reach = (half - 1.0 / std::min(sx, sy)) / M;
  const double inner = R / M;

  // Hermite warp from the lens's distance R/M (slope 1/M) at the circle to the
  // window's own distance R+W (slope 1) at the collar's edge. Returns the
  // window distance shown at collar radius `r` and its radial derivative.
  const auto warp = [&](double r, double* slope) {
    const double s = (r - R) / W, s2 = s * s, s3 = s2 * s;
    *slope = ((6 * s2 - 6 * s) * inner + (6 * s - 6 * s2) * (R + W)) / W +
             (3 * s2 - 4 * s + 1) / M + (3 * s2 - 2 * s);
    return (2 * s3 - 3 * s2 + 1) * inner + (s3 - 2 * s2 + s) * (W / M) +
           (-2 * s3 + 3 * s2) * (R + W) + (s3 - s2) * W;
  };
  // Premultiplied colour shown at window distance `rho` along (ux, uy); false
  // where neither frame covers it.
  const auto shade = [&](double rho, double ux, double uy, double c[4]) {
    double lc[4] = {0, 0, 0, 0}, mc[4] = {0, 0, 0, 0};
    const double wl = 1.0 - SmoothStep(inner, lens_reach, rho);
    bool have_l = false, have_m = false;
    if (wl > 0)
      have_l = Sample(lens, (half + ux * rho * M) * sx, (half + uy * rho * M) * sy, lc);
    if (wl < 1 && have_main) {
      const PointF q = to_main.Apply(PointF{in.center.x + ux * rho, in.center.y + uy * rho});
      have_m = Sample(in.main, q.x * in.main_scale, q.y * in.main_scale, mc);
    }
    if (!have_l && !have_m) return false;
    for (int k = 0; k < 4; ++k)
      c[k] = (have_l ? lc[k] * wl : 0.0) + (have_m ? mc[k] * (1 - wl) : 0.0);
    return true;
  };
  constexpr int kMaxTaps = 8;

  for (int j = 0; j < h; ++j) {
    uint8_t* row = out->data() + static_cast<size_t>(j) * w * 4;
    const uint8_t* src = lens.pixels + static_cast<size_t>(j) * lens.stride;
    for (int i = 0; i < w; ++i) {
      const double dx = (i + 0.5) / sx - half, dy = (j + 0.5) / sy - half;
      const double r = std::hypot(dx, dy);
      if (r <= R) {
        std::copy(src + i * 4, src + i * 4 + 4, row + i * 4);
        continue;
      }
      if (r > R + W || !(W > 0)) continue;
      const double ux = dx / r, uy = dy / r;
      // The warp compresses the map radially by up to several times; one tap
      // per source pixel the output pixel spans keeps the band from aliasing.
      double slope = 1.0;
      warp(r, &slope);
      const double px = 1.0 / sx;  // one output pixel, in points
      const int taps = std::clamp(static_cast<int>(std::ceil(slope)), 1, kMaxTaps);
      double sum[4] = {0, 0, 0, 0};
      int got = 0;
      for (int t = 0; t < taps; ++t) {
        const double rt = std::clamp(r + ((t + 0.5) / taps - 0.5) * px, R, R + W);
        double unused, c[4];
        if (!shade(warp(rt, &unused), ux, uy, c)) continue;
        for (int k = 0; k < 4; ++k) sum[k] += c[k];
        ++got;
      }
      if (got == 0) continue;
      for (int k = 0; k < 4; ++k)
        row[i * 4 + k] = static_cast<uint8_t>(std::clamp(sum[k] / taps + 0.5, 0.0, 255.0));
    }
  }
  return true;
}

}  // namespace view
}  // namespace fv
