// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.
#include <gtest/gtest.h>

#include <map>
#include <string>

#include "fv_desk_base_map.h"
#include "fv_desk_fake.h"
#include "fvkit/app/type_registry.h"
#include "fvkit/overlay/feature_overlay.h"
#include "fvkit/overlay/point_overlay.h"
#include "fvkit/raster.h"

namespace {

using fv::FeatureOverlay;
using fv::GeoPoint;
using fv::desk::FakeDesk;
using fv::desk::LayerRow;

const std::string kRivers = FV_FEATURE_RIVERS;

/// Pixels whose colour is the river blue (30, 90, 200) or close to it.
int Blue(const fv::PixelBuffer& b) {
  int n = 0;
  for (int y = 0; y < b.Height(); ++y) {
    const unsigned char* row = b.Row(y);
    for (int x = 0; x < b.Width(); ++x) {
      const unsigned char* p = row + 4 * x;
      if (p[2] > 120 && p[0] < 80 && p[1] < 130) ++n;
    }
  }
  return n;
}

/// A FakeDesk on Charleston harbour with the rivers sample open.
class LayersTest : public ::testing::Test {
 protected:
  void SetUp() override {
    auto& mv = fd_.desk().map_view();
    mv.SetViewport(mv.View().WithCamera(GeoPoint{32.86, -79.95}, 250000, 0));
    fd_.shell().files_to_open = {kRivers};
    ASSERT_TRUE(fd_.Run({"overlay.open"}).ok());
    ASSERT_TRUE(fd_.shell().errors.empty()) << fd_.shell().errors[0].message;
  }
  std::vector<LayerRow> Rows() { return fd_.desk().layers().Rows(); }

  FakeDesk fd_{400, 400};
};

TEST_F(LayersTest, FakeDeskRendersTheRiversSample) {
  auto features = fd_.desk().overlays().OfType(FeatureOverlay::kTypeId);
  ASSERT_EQ(features.size(), 1u);
  EXPECT_EQ(features[0]->Name(), "Charleston rivers");
  EXPECT_EQ(features[0]->AsPersistence()->file_spec(), kRivers);
  fv::PixelBuffer buf;
  ASSERT_TRUE(fd_.Render(&buf).ok());
  EXPECT_GT(Blue(buf), 300);

  // Labelled by name: the halo puts white pixels on the black background.
  if (fv::desk::HostLabelFont().empty()) GTEST_SKIP() << "no label font on this machine";
  auto* overlay = static_cast<FeatureOverlay*>(features[0].get());
  fv::FeatureStyle style = overlay->style();
  style.label.field = "name";
  overlay->SetStyle(style);
  fv::PixelBuffer labelled;
  ASSERT_TRUE(fd_.Render(&labelled).ok());
  int white = 0;
  for (int y = 0; y < labelled.Height(); ++y)
    for (int x = 0; x < labelled.Width(); ++x)
      if (labelled.Row(y)[4 * x] > 160 && labelled.Row(y)[4 * x + 1] > 160) ++white;
  EXPECT_GT(white, 50);
}

TEST_F(LayersTest, RowsListTheStackTopFirst) {
  ASSERT_TRUE(fd_.Run({std::string("overlay.toggle.") + fv::app::kGridTypeId,
                       std::string("overlay.new.") + fv::PointOverlay::kTypeId})
                  .ok());
  const auto rows = Rows();
  ASSERT_EQ(rows.size(), 3u);
  // Display order puts points (950) over feature layers (940) over the grid (900).
  EXPECT_EQ(rows[0].type_name, "Points");
  EXPECT_EQ(rows[1].type_name, "Feature Layer");
  EXPECT_EQ(rows[2].type_name, "Lat/Lon Grid");
  EXPECT_EQ(rows[1].name, "Charleston rivers");
  EXPECT_TRUE(rows[1].has_opacity);
  EXPECT_FALSE(rows[0].has_opacity);
  EXPECT_TRUE(rows[0].current);  // the newest overlay
  EXPECT_EQ(rows[1].icon, "features");
}

TEST_F(LayersTest, HidingAndFadingRedrawTheLayer) {
  fv::PixelBuffer before;
  ASSERT_TRUE(fd_.Render(&before).ok());
  const int full = Blue(before);
  const uint64_t gen = fd_.desk().LayersGeneration();
  const int invalidates = fd_.shell().invalidate_calls;

  ASSERT_TRUE(fd_.desk().SetLayerVisible(0, false).ok());
  EXPECT_GT(fd_.desk().LayersGeneration(), gen);
  EXPECT_GT(fd_.shell().invalidate_calls, invalidates);
  EXPECT_FALSE(Rows()[0].visible);
  fv::PixelBuffer hidden;
  ASSERT_TRUE(fd_.Render(&hidden).ok());
  EXPECT_EQ(Blue(hidden), 0);

  ASSERT_TRUE(fd_.desk().SetLayerVisible(0, true).ok());
  ASSERT_TRUE(fd_.desk().SetLayerOpacity(0, 30).ok());
  EXPECT_EQ(Rows()[0].opacity, 30);
  fv::PixelBuffer faded;
  ASSERT_TRUE(fd_.Render(&faded).ok());
  EXPECT_LT(Blue(faded), full / 4);  // a 30% blue over black is too dark to count

  EXPECT_EQ(fd_.desk().SetLayerVisible(9, false).code, fv::kInvalidArg);
}

TEST_F(LayersTest, OpacityIsRefusedWhereItDoesNothing) {
  ASSERT_TRUE(fd_.Run({std::string("overlay.toggle.") + fv::app::kGridTypeId}).ok());
  const auto rows = Rows();
  ASSERT_EQ(rows[1].type_name, "Lat/Lon Grid");
  EXPECT_EQ(fd_.desk().SetLayerOpacity(1, 50).code, fv::kUnsupported);
}

TEST_F(LayersTest, MovingAndSelectingRows) {
  ASSERT_TRUE(fd_.Run({std::string("overlay.toggle.") + fv::app::kGridTypeId}).ok());
  ASSERT_EQ(Rows()[0].type_name, "Feature Layer");
  const uint64_t gen = fd_.desk().LayersGeneration();
  ASSERT_TRUE(fd_.desk().MoveLayer(1, 0).ok());  // the grid over the rivers
  EXPECT_EQ(Rows()[0].type_name, "Lat/Lon Grid");
  EXPECT_GT(fd_.desk().LayersGeneration(), gen);
  ASSERT_TRUE(fd_.desk().MoveLayer(0, 1).ok());
  EXPECT_EQ(Rows()[0].type_name, "Feature Layer");

  ASSERT_TRUE(fd_.desk().SelectLayer(1).ok());
  EXPECT_TRUE(Rows()[1].current);
  EXPECT_FALSE(Rows()[0].current);
  EXPECT_EQ(fd_.desk().MoveLayer(0, 5).code, fv::kInvalidArg);
}

TEST_F(LayersTest, OpacitySurvivesTheWorkspace) {
  ASSERT_TRUE(fd_.desk().SetLayerOpacity(0, 45).ok());
  const fv::desk::Workspace saved = fd_.desk().CaptureWorkspace();
  EXPECT_EQ(saved.overlays.at("0.opacity"), "45");

  FakeDesk other(400, 400);
  EXPECT_EQ(other.desk().ApplyWorkspace(saved), fv::app::FlowResult::kDone);
  const auto rows = other.desk().layers().Rows();
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].opacity, 45);
}

TEST_F(LayersTest, LayersCommandAsksTheShell) {
  ASSERT_TRUE(fd_.Run({"overlay.layers"}).ok());
  EXPECT_EQ(fd_.shell().layers_shown, 1);
}

TEST_F(LayersTest, TheToolbarToggleFollowsWhatTheShellReports) {
  const auto& bar = fd_.desk().menus().Toolbar();
  ASSERT_FALSE(bar.empty());
  EXPECT_EQ(bar.front().command_id, "overlay.layers_panel");
  EXPECT_FALSE(fd_.desk().commands().IsChecked("overlay.layers_panel"));
  ASSERT_TRUE(fd_.Run({"overlay.layers_panel"}).ok());
  EXPECT_EQ(fd_.shell().layers_shown, 1);
  fd_.desk().SetLayersShown(true);
  EXPECT_TRUE(fd_.desk().commands().IsChecked("overlay.layers_panel"));
  ASSERT_TRUE(fd_.Run({"overlay.layers_panel"}).ok());
  EXPECT_EQ(fd_.shell().layers_hidden, 1);
}

}  // namespace

namespace {

/// A static overlay with a two-level sublayer tree: "raster" > {"cadrg", "geotiff"}, and a leaf "osm".
class TreeOverlay : public fv::Overlay, public fv::app::Sublayers {
 public:
  TreeOverlay() : Overlay("Tree") {}
  fv::app::Sublayers* AsSublayers() override { return this; }
  std::vector<fv::app::SublayerNode> SublayerTree() override {
    fv::app::SublayerNode raster{"raster", "Raster", "", true, {}};
    raster.children.push_back({"cadrg", "CADRG", "3 files", shown_["cadrg"], {}});
    raster.children.push_back({"geotiff", "GeoTIFF", "", shown_["geotiff"], {}});
    return {raster, {"osm", "OpenStreetMap", "", shown_["osm"], {}}};
  }
  void SetSublayersShown(const std::vector<std::string>& ids, bool shown) override {
    calls.push_back(ids);
    for (const std::string& id : ids) shown_[id] = shown;
  }
  std::vector<std::vector<std::string>> calls;

 private:
  std::map<std::string, bool> shown_{{"cadrg", true}, {"geotiff", false}, {"osm", true}};
};

}  // namespace

TEST_F(LayersTest, SublayerTreeIsListedFlatWithParentStateFromItsLeaves) {
  fv::app::OverlayTypeDesc d;
  d.id = "test.tree";
  d.display_name = "Tree";
  d.factory = [] { return std::make_shared<TreeOverlay>(); };
  ASSERT_TRUE(fd_.desk().types().Register(d).ok());
  ASSERT_TRUE(fd_.desk().session().ToggleStatic("test.tree") == fv::app::FlowResult::kDone);
  auto tree = std::static_pointer_cast<TreeOverlay>(fd_.desk().overlays().FirstOfType("test.tree"));
  ASSERT_NE(tree, nullptr);

  std::vector<LayerRow> rows = Rows();
  size_t row = 0;
  while (row < rows.size() && rows[row].overlay != tree.get()) ++row;
  ASSERT_LT(row, rows.size());
  const auto& subs = rows[row].sublayers;
  ASSERT_EQ(subs.size(), 4u);
  EXPECT_EQ(subs[0].label, "Raster");
  EXPECT_EQ(subs[0].depth, 0);
  EXPECT_TRUE(subs[0].has_children);
  EXPECT_EQ(subs[0].shown, 1);  // one of two leaves shown
  EXPECT_EQ(subs[1].label, "CADRG");
  EXPECT_EQ(subs[1].depth, 1);
  EXPECT_EQ(subs[1].detail, "3 files");
  EXPECT_EQ(subs[1].shown, 2);
  EXPECT_EQ(subs[2].shown, 0);
  EXPECT_EQ(subs[3].label, "OpenStreetMap");
  EXPECT_EQ(subs[3].depth, 0);
  // Every other layer has none.
  EXPECT_TRUE(rows[row == 0 ? 1 : 0].sublayers.empty());

  // A parent's check box sets every leaf under it in one call.
  const uint64_t gen = fd_.desk().LayersGeneration();
  ASSERT_TRUE(fd_.desk().SetSublayerShown(row, 0, true).ok());
  ASSERT_EQ(tree->calls.size(), 1u);
  EXPECT_EQ(tree->calls[0], (std::vector<std::string>{"cadrg", "geotiff"}));
  EXPECT_GT(fd_.desk().LayersGeneration(), gen);
  EXPECT_EQ(Rows()[row].sublayers[0].shown, 2);
  EXPECT_EQ(fd_.desk().SetSublayerShown(row, 9, true).code, fv::kInvalidArg);
  EXPECT_EQ(fd_.desk().SetSublayerShown(row == 0 ? 1 : 0, 0, true).code, fv::kUnsupported);
}
