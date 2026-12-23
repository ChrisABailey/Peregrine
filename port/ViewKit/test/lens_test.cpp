// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// Magnifier geometry and product choice.

#include "fv_view_lens.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace {

using fv::GeoPoint;
using fv::ProjectionType;
using fv::view::LadderProduct;
using fv::view::Lens;
using fv::view::LensChart;
using fv::view::LensProduct;
using fv::view::PointF;
using fv::view::Viewport;

// A 1:1M view over Charleston, 1000x600 points on a 2x screen.
Viewport Main(double rotation = 0.0, ProjectionType type = ProjectionType::kEqualArc) {
  return Viewport::Make(GeoPoint{32.78, -79.93}, 1.0e6, rotation)
      .WithProjectionType(type)
      .WithSurface(1000, 600, 2.0, 0.25);
}

LadderProduct Product(int64_t id, double denom) {
  LadderProduct p;
  p.series_id = id;
  p.format = "cadrg";
  p.series_key = "S" + std::to_string(id);
  p.scale_denom = denom;
  return p;
}

TEST(Lens, StartsHiddenAtTheCentreAtTwoTimes) {
  Lens lens;
  const Viewport main = Main();
  EXPECT_FALSE(lens.Visible());
  EXPECT_DOUBLE_EQ(lens.Magnification(), 2.0);
  EXPECT_EQ(lens.Chart(), LensChart::kFiner);
  EXPECT_DOUBLE_EQ(lens.Diameter(main), 120.0);  // 20% of 600
  EXPECT_NEAR(lens.Center(main).x, main.SurfaceCenter().x, 1e-9);
  EXPECT_NEAR(lens.Center(main).y, main.SurfaceCenter().y, 1e-9);
  const uint64_t g = lens.Generation();
  lens.SetVisible(true);
  EXPECT_TRUE(lens.Visible());
  EXPECT_GT(lens.Generation(), g);
}

TEST(Lens, TheCircleStaysOnTheSurface) {
  Lens lens;
  const Viewport main = Main();
  lens.MoveTo(PointF{5, 590});
  EXPECT_DOUBLE_EQ(lens.Center(main).x, 78.0);  // radius 60 plus an 18-point collar
  EXPECT_DOUBLE_EQ(lens.Center(main).y, 522.0);
  lens.MoveTo(PointF{400, 300});
  EXPECT_TRUE(lens.Hit(main, PointF{400 + 59, 300}));
  EXPECT_FALSE(lens.Hit(main, PointF{400 + 61, 300}));
  // A smaller window shrinks the lens and pulls it back on.
  const Viewport small = main.WithSurface(300, 200, 2.0, 0.25);
  EXPECT_DOUBLE_EQ(lens.Diameter(small), 40.0);
  EXPECT_DOUBLE_EQ(lens.Center(small).x, 274.0);
}

TEST(Lens, MagnificationStepsThroughTwoFourEight) {
  Lens lens;
  EXPECT_FALSE(lens.StepMagnification(-1));
  EXPECT_TRUE(lens.StepMagnification(1));
  EXPECT_DOUBLE_EQ(lens.Magnification(), 4.0);
  EXPECT_TRUE(lens.StepMagnification(1));
  EXPECT_DOUBLE_EQ(lens.Magnification(), 8.0);
  EXPECT_FALSE(lens.StepMagnification(1));
  lens.SetMagnification(3.1);
  EXPECT_DOUBLE_EQ(lens.Magnification(), 4.0);
}

TEST(Lens, TheViewIsCentredOnThePositionUnderTheLens) {
  for (ProjectionType type : {ProjectionType::kEqualArc, ProjectionType::kLambert,
                              ProjectionType::kMercator}) {
    Lens lens;
    const Viewport main = Main(30.0, type);
    lens.MoveTo(PointF{750, 200});
    lens.SetMagnification(4.0);
    const Viewport v = lens.ViewFor(main);
    ASSERT_TRUE(v.HasSurface());
    EXPECT_DOUBLE_EQ(v.ScaleDenom(), 2.5e5);
    EXPECT_EQ(v.Type(), type);
    EXPECT_DOUBLE_EQ(v.WidthPt(), 120.0 * 1.3);
    EXPECT_EQ(v.PixelWidth(), v.PixelHeight());
    EXPECT_DOUBLE_EQ(v.DisplayScale(), 2.0);
    const GeoPoint want = main.GeoAt(PointF{750, 200});
    const GeoPoint got = v.GeoAt(v.SurfaceCenter());
    EXPECT_NEAR(got.lat, want.lat, 1e-6) << static_cast<int>(type);
    EXPECT_NEAR(got.lon, want.lon, 1e-6) << static_cast<int>(type);
    // A point beside the lens centre lands the magnification further out in the lens.
    const GeoPoint beside = main.GeoAt(PointF{760, 200});
    PointF at;
    ASSERT_TRUE(v.PointFor(beside, &at));
    EXPECT_NEAR(at.x - v.SurfaceCenter().x, 40.0, 0.5) << static_cast<int>(type);
    EXPECT_NEAR(at.y - v.SurfaceCenter().y, 0.0, 0.5) << static_cast<int>(type);
  }
}

TEST(Lens, TheFinerChartIsTheOneNearestTheLensScale) {
  const std::vector<LadderProduct> c = {Product(1, 1e6), Product(2, 5e5), Product(3, 2.5e5)};
  const LadderProduct main = c[0];
  EXPECT_EQ(LensProduct(LensChart::kFiner, 5e5, &main, c)->series_id, 2);
  EXPECT_EQ(LensProduct(LensChart::kFiner, 2.5e5, &main, c)->series_id, 3);
  EXPECT_EQ(LensProduct(LensChart::kFiner, 1.25e5, &main, c)->series_id, 3);
  // Halfway between two charts: the finer one.
  const std::vector<LadderProduct> gap = {Product(1, 1e6), Product(3, 2.5e5)};
  EXPECT_EQ(LensProduct(LensChart::kFiner, 5e5, &main, gap)->series_id, 3);
  // Same: the main product whatever is under the lens.
  EXPECT_EQ(LensProduct(LensChart::kSame, 2.5e5, &main, c)->series_id, 1);
  // Nothing covers the lens centre: the main product is kept.
  EXPECT_EQ(LensProduct(LensChart::kFiner, 5e5, &main, {})->series_id, 1);
  EXPECT_EQ(LensProduct(LensChart::kFiner, 5e5, nullptr, {}), nullptr);
}

}  // namespace

namespace collar {

using fv::view::Affine;
using fv::view::CollarInput;
using fv::view::ComposeCollar;
using fv::view::ImageRef;

/// A square opaque image whose red channel is `red(i)` in column i.
std::vector<uint8_t> Ramp(int side, double (*red)(int)) {
  std::vector<uint8_t> px(static_cast<size_t>(side) * side * 4);
  for (int j = 0; j < side; ++j)
    for (int i = 0; i < side; ++i) {
      uint8_t* p = &px[(static_cast<size_t>(j) * side + i) * 4];
      p[0] = static_cast<uint8_t>(std::lround(red(i)));
      p[1] = 0;
      p[2] = static_cast<uint8_t>(j % 2 ? 100 : 101);
      p[3] = 255;
    }
  return px;
}

// Window 256x256 at 1x, lens of radius 40 at (128, 128), 2x, collar 12,
// lens frame 104 points. Both frames carry the window x they show in red.
constexpr int kLensSide = 104;
double MainRed(int i) { return i; }
double LensRed(int i) { return 128.0 + ((i + 0.5) - kLensSide / 2.0) / 2.0; }

CollarInput Input(const std::vector<uint8_t>& lens, const std::vector<uint8_t>* main) {
  CollarInput in;
  in.lens = ImageRef{lens.data(), kLensSide, kLensSide, kLensSide * 4};
  in.lens_side = kLensSide;
  if (main) in.main = ImageRef{main->data(), 256, 256, 256 * 4};
  in.main_scale = 1.0;
  in.main_placement = Affine{};
  in.center = PointF{128, 128};
  in.radius = 40;
  in.collar = 12;
  in.magnification = 2;
  return in;
}

const uint8_t* At(const std::vector<uint8_t>& px, int i, int j) {
  return &px[(static_cast<size_t>(j) * kLensSide + i) * 4];
}

}  // namespace collar

TEST(LensCollar, KeepsTheLensInsideAndClearsBeyondTheCollar) {
  const auto lens = collar::Ramp(collar::kLensSide, collar::LensRed);
  const auto main = collar::Ramp(256, collar::MainRed);
  std::vector<uint8_t> out;
  ASSERT_TRUE(fv::view::ComposeCollar(collar::Input(lens, &main), &out));
  ASSERT_EQ(out.size(), lens.size());
  for (int k = 0; k < 4; ++k) {
    EXPECT_EQ(collar::At(out, 52, 52)[k], collar::At(lens, 52, 52)[k]);
    EXPECT_EQ(collar::At(out, 20, 52)[k], collar::At(lens, 20, 52)[k]);  // r = 31.5
  }
  EXPECT_EQ(collar::At(out, 0, 0)[3], 0);  // the corner, past the collar
  EXPECT_EQ(collar::At(out, 52, 0)[3], 255);  // r = 51.5, the collar's last pixel
}

TEST(LensCollar, TheMapIsContinuousFromTheLensToTheWindow) {
  const auto lens = collar::Ramp(collar::kLensSide, collar::LensRed);
  const auto main = collar::Ramp(256, collar::MainRed);
  std::vector<uint8_t> out;
  ASSERT_TRUE(fv::view::ComposeCollar(collar::Input(lens, &main), &out));
  // Along the +x radius the red channel is the window x shown there.
  double prev = 0;
  for (int i = 52; i < collar::kLensSide; ++i) {
    const double red = collar::At(out, i, 52)[0];
    EXPECT_GE(red + 1.0, prev) << i;  // the warp never folds back
    prev = red;
  }
  EXPECT_NEAR(collar::At(out, 92, 52)[0], 128 + 20.25, 1.0);  // r = 40.5: the lens's own x
  EXPECT_NEAR(collar::At(out, 103, 52)[0], 128 + 51.5, 1.5);  // r = 51.5: the window's x
}

TEST(LensCollar, WithoutAMainFrameTheCollarFadesOut) {
  const auto lens = collar::Ramp(collar::kLensSide, collar::LensRed);
  std::vector<uint8_t> out;
  ASSERT_TRUE(fv::view::ComposeCollar(collar::Input(lens, nullptr), &out));
  EXPECT_EQ(collar::At(out, 52, 52)[3], 255);
  EXPECT_EQ(collar::At(out, 103, 52)[3], 0);
  std::vector<uint8_t> none;
  EXPECT_FALSE(fv::view::ComposeCollar(fv::view::CollarInput{}, &none));
}
