// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// packages_test.cpp — overlay packages in the shown map window: the shipped
/// ones load, a package's SVG art reaches the toolbar and the layers panel,
/// the coverage package's sublayer tree is listed and hides its tiles, and keys pressed on the map reach a package's editor. Needs a display
/// (run under xvfb-run).

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "app_paths.h"
#include "fv_desk_python_plugin.h"
#include "map_window.h"
#include "package_icon.h"
#include "test/test_support.h"

namespace fs = std::filesystem;

namespace peregrine {
namespace {

using test::Drain;
using test::Scratch;
using test::SpinUntil;

/// Every widget of type `W` under `root`, in preorder.
template <typename W>
void Collect(Gtk::Widget& root, std::vector<W*>* out) {
  if (auto* w = dynamic_cast<W*>(&root)) out->push_back(w);
  for (Gtk::Widget* c = root.get_first_child(); c; c = c->get_next_sibling()) Collect(*c, out);
}

/// A shown map window whose user package directory is a scratch one.
class PackagesTest : public test::DisplayTest {
 protected:
  void SetUp() override {
    test::DisplayTest::SetUp();
    if (IsSkipped()) return;
    if (const char* v = std::getenv("XDG_DATA_HOME")) data_home_ = v;
    setenv("XDG_DATA_HOME", scratch_.Path("data").c_str(), 1);
    UseBuildTreePythonBridge();
    window_ = std::make_unique<MapWindow>();
    window_->present();
    ASSERT_TRUE(SpinUntil([&] { return window_->canvas().get_width() > 0; }));
  }

  void TearDown() override {
    if (!window_) return;
    host().WaitForRender();
    window_.reset();
    Drain();
    setenv("XDG_DATA_HOME", data_home_.c_str(), 1);
  }

  fv::desk::DeskHost& host() { return window_->host(); }

  void Install(const char* pgpkg) {
    const fv::desk::HostInstallOutcome o = host().InstallPackage(pgpkg);
    ASSERT_EQ(o.error, "");
    ASSERT_TRUE(o.live);
    Drain();
  }

  /// The toolbar button whose tooltip is `label`, or null.
  Gtk::Button* ToolbarButton(const std::string& label) {
    std::vector<Gtk::Button*> buttons;
    Collect(*window_->get_titlebar(), &buttons);
    for (Gtk::Button* b : buttons)
      if (b->get_tooltip_text().raw() == label) return b;
    return nullptr;
  }

  /// Emits a key press on the map widget's key controller; true when used.
  bool Press(guint keyval) {
    auto controllers = window_->canvas().observe_controllers();
    for (guint i = 0; i < controllers->get_n_items(); ++i) {
      auto item = controllers->get_object(i);
      if (!GTK_IS_EVENT_CONTROLLER_KEY(item->gobj())) continue;
      gboolean used = FALSE;
      g_signal_emit_by_name(item->gobj(), "key-pressed", keyval, 0u, GdkModifierType(0), &used);
      return used;
    }
    ADD_FAILURE() << "the map widget has no key controller";
    return false;
  }

  void Click(double x, double y) {
    host().PointerDown(x, y);
    host().PointerUp(x, y);
  }

  /// True when the map's context menu at `x, y` has an entry `label`; the
  /// analysis editor offers Finish Measurement only while one is being drawn.
  bool MapMenuOffers(const std::string& label, double x, double y) {
    const int n = host().OpenMapMenu(x, y);
    for (int i = 0; i < n; ++i)
      if (host().MapMenuEntryAt(i).label == label) return true;
    return false;
  }

  std::string data_home_;
  Scratch scratch_;
  std::unique_ptr<MapWindow> window_;
};

TEST_F(PackagesTest, ShippedPackagesLoadFromTheBuildTree) {
  EXPECT_EQ(fs::path(SystemPackagesDirectory()).filename(), "packages");
  bool osm = false;
  for (int i = 0; i < host().PackageCount(); ++i) {
    const fv::desk::HostPackage p = host().PackageAt(i);
    EXPECT_EQ(p.reason, "") << p.id;
    osm |= p.id == "peregrine.osm";
  }
  EXPECT_TRUE(osm);
  EXPECT_TRUE(host().IsEnabled("overlay.toggle.peregrine.osm.overlay"));
}

TEST_F(PackagesTest, PackageArtReachesTheToolbarAndTheLayersPanel) {
  if (!PackageIcon::CanLoad(std::string(FV_SOURCE_DIR) +
                            "/port/sdk/examples/rangerings-c/package/resources/rings.svg"))
    GTEST_SKIP() << "gdk-pixbuf has no SVG loader (librsvg2-common)";
  Install(FV_RANGERINGS_PGPKG);
  window_->Execute("overlay.new.com.example.rangerings.rings");
  ASSERT_TRUE(SpinUntil([&] { return ToolbarButton("Show Labels") != nullptr; }));
  EXPECT_NE(dynamic_cast<PackageIcon*>(ToolbarButton("Show Labels")->get_child()), nullptr);
  std::vector<PackageIcon*> icons;
  Collect(*window_->get_titlebar(), &icons);
  EXPECT_GE(icons.size(), 2u) << "the editor's mode button and its tool";

  window_->SetLayersShown(true);
  icons.clear();
  Collect(static_cast<Gtk::Widget&>(window_->layers_panel()), &icons);
  EXPECT_FALSE(icons.empty());
  window_->SetLayersShown(false);
}

/// The map coverage layer over a catalog of the sample GeoTIFF and DTED files.
class CoverageTreeTest : public PackagesTest {
 protected:
  void SetUp() override {
    PackagesTest::SetUp();
    if (IsSkipped() || HasFatalFailure()) return;
    fv::desk::PythonBridge* bridge = nullptr;
    if (!fv::desk::LoadPythonBridge(&bridge).ok()) GTEST_SKIP() << "no Python bridge";
    const char* env = std::getenv("FVW_TESTDATA_DIR");
    const fs::path data = fs::absolute(env ? env : "");
    if (!fs::is_directory(data / "geotiff") || !fs::is_directory(data / "dted"))
      GTEST_SKIP() << "FVW_TESTDATA_DIR has no sample data";
    // Map Data Sources asks where to save the new catalog.
    host().SetRequestHandler(
        [](void* context) {
          auto& t = *static_cast<CoverageTreeTest*>(context);
          t.host().AnswerPath(t.scratch_.Path("coverage.sqlite"));
          t.host().AnswerIndex(0);
        },
        this);
    window_->Execute("map.sources");
    host().SetRequestHandler(nullptr, nullptr);
    ASSERT_EQ(host().AddScanRoot((data / "geotiff").string()), "");
    ASSERT_EQ(host().AddScanRoot((data / "dted").string()), "");
    ASSERT_EQ(host().GenerateCoverage(), "");
    ASSERT_TRUE(SpinUntil([&] { return !host().JobActive(); }, 120));
    window_->Execute("overlay.toggle.peregrine.coverage.overlay");
    window_->Execute("overlay.layers");
    ASSERT_TRUE(SpinUntil([&] { return panel().get_visible(); }));
    panel().ShowView("sources");
    ASSERT_TRUE(SpinUntil([&] { return Find("GeoTIFF") >= 0 || Find("Raster") >= 0; }));
  }

  LayersPanel& panel() { return window_->layers_panel(); }

  /// The Sources row of the sublayer labelled `label`; -1 when it is not listed.
  int Find(const std::string& label) {
    for (int i = 0; panel().sources_list().get_row_at_index(i); ++i) {
      const int sub = panel().SublayerEntry(i);
      if (sub >= 0 && host().SublayerLabel(panel().SourceEntry(i).second, sub) == label) return i;
    }
    return -1;
  }

  /// 0 off, 1 mixed, 2 on, as the row's check box shows it.
  int BoxState(int index) {
    Gtk::CheckButton* box = Box(index);
    return box == nullptr ? -1 : box->get_inconsistent() ? 1 : box->get_active() ? 2 : 0;
  }

  void ClickBox(int index) {
    ASSERT_NE(Box(index), nullptr);
    Box(index)->set_active(!Box(index)->get_active());
    Drain();
  }

  Gtk::CheckButton* Box(int index) {
    Gtk::ListBoxRow* row = panel().sources_list().get_row_at_index(index);
    std::vector<Gtk::CheckButton*> boxes;
    if (row) Collect(static_cast<Gtk::Widget&>(*row), &boxes);
    return boxes.empty() ? nullptr : boxes.front();
  }

  int RowCount() {
    int n = 0;
    while (panel().sources_list().get_row_at_index(n)) ++n;
    return n;
  }
};

TEST_F(CoverageTreeTest, CheckBoxesFollowTheTree) {
  // Raster has one product here, so its series are listed directly under it.
  const int raster = Find("Raster");
  ASSERT_GE(raster, 0);
  const int layer = panel().SourceEntry(raster).second;
  EXPECT_EQ(host().SublayerCount(layer) + 2, RowCount()) << "source, layer, then the whole tree";
  ASSERT_EQ(host().SublayerDepth(layer, panel().SublayerEntry(raster + 2)), 1) << "two GeoTIFF series";
  EXPECT_EQ(BoxState(raster), 2);

  // One series off makes its map type mixed; clicking the mixed box shows both.
  ClickBox(raster + 1);
  EXPECT_EQ(BoxState(raster + 1), 0);
  EXPECT_EQ(BoxState(raster), 1);
  ClickBox(raster);
  EXPECT_EQ(BoxState(raster + 1), 2);
  EXPECT_EQ(BoxState(raster), 2);
  ClickBox(raster);
  EXPECT_EQ(BoxState(raster), 0);
  EXPECT_EQ(BoxState(raster + 2), 0);
}

TEST_F(CoverageTreeTest, HidingASeriesTakesItsTilesOffTheMap) {
  window_->GoTo(32.5814, -80.1416, 6714);
  host().WaitForRender();
  const double x = window_->canvas().get_width() / 2.0, y = window_->canvas().get_height() / 2.0;
  auto tip_names_a_tiff = [&] {
    host().Hover(x + 1, y);
    host().Hover(x, y);
    return host().HoverToolTip().find("22620e2710n") != std::string::npos;
  };
  EXPECT_TRUE(SpinUntil(tip_names_a_tiff)) << host().HoverToolTip();
  ClickBox(Find("Raster"));
  EXPECT_TRUE(SpinUntil([&] { return !tip_names_a_tiff(); })) << host().HoverToolTip();
}

TEST_F(CoverageTreeTest, CollapseAndSelectionSurviveAReload) {
  const int raster = Find("Raster");
  const int rows = RowCount();
  Gtk::ListBox& list = panel().sources_list();
  list.select_row(*list.get_row_at_index(raster + 1));
  Drain();
  EXPECT_TRUE(host().LayerCurrent(panel().SourceEntry(raster).second));
  EXPECT_FALSE(panel().up_button().get_sensitive());
  EXPECT_FALSE(panel().down_button().get_sensitive());
  EXPECT_FALSE(panel().MoveSelectedSourceRow(+1));
  panel().Reload();
  ASSERT_NE(list.get_selected_row(), nullptr);
  EXPECT_EQ(list.get_selected_row()->get_index(), raster + 1);

  // Folding a map type selects it when the selection was inside.
  panel().SetRowExpanded(raster, false);
  EXPECT_EQ(RowCount(), rows - 2);
  panel().Reload();
  EXPECT_EQ(RowCount(), rows - 2);
  EXPECT_EQ(list.get_selected_row()->get_index(), raster);
  panel().SetRowExpanded(raster, true);
  EXPECT_EQ(RowCount(), rows);

  // The menu is the layer's.
  panel().ShowMenuAt(raster + 1, 10, 10);
  EXPECT_TRUE(host().IsEnabled("layers.properties"));
  ASSERT_TRUE(panel().menu().get_menu_model());
  EXPECT_GT(panel().menu().get_menu_model()->get_n_items(), 0);
  panel().menu().popdown();
}

TEST_F(CoverageTreeTest, ScrollPositionSurvivesAReload) {
  window_->set_default_size(900, 260);
  auto scroll = panel().sources_scroll().get_vadjustment();
  if (!SpinUntil([&] { return scroll->get_upper() - scroll->get_page_size() > 30; }, 3))
    GTEST_SKIP() << "the tree fits the panel";
  scroll->set_value(30);
  Drain();
  ClickBox(RowCount() - 1);
  SpinUntil([] { return false; }, 0.3);
  EXPECT_EQ(scroll->get_value(), 30);
}

TEST_F(PackagesTest, ReturnAndEscapeReachAPackageEditor) {
  fv::desk::PythonBridge* bridge = nullptr;
  if (!fv::desk::LoadPythonBridge(&bridge).ok()) GTEST_SKIP() << "no Python bridge";
  Install(FV_ANALYSIS_PGPKG);
  window_->GoTo(32.78, -79.93, 100000);
  window_->Execute("overlay.new.com.example.analysis.measure");
  ASSERT_TRUE(SpinUntil([&] { return ToolbarButton("Path") != nullptr; }));
  auto* path = dynamic_cast<Gtk::ToggleButton*>(ToolbarButton("Path"));
  ASSERT_NE(path, nullptr);
  const double x = window_->canvas().get_width() / 2.0, y = window_->canvas().get_height() / 2.0;

  // Return finishes a path, which Edit ▸ Undo takes back.
  ASSERT_TRUE(path->activate_action(path->get_action_name()));
  Click(x - 80, y);
  Click(x, y - 60);
  Click(x + 80, y);
  ASSERT_TRUE(MapMenuOffers("Finish Measurement", x, y));
  EXPECT_TRUE(Press(GDK_KEY_Return));
  EXPECT_FALSE(MapMenuOffers("Finish Measurement", x, y));
  ASSERT_TRUE(host().IsEnabled("edit.undo"));
  EXPECT_EQ(host().Execute("edit.undo"), "");

  // Escape drops the path being drawn. Return disarmed the tool, which the
  // button shows from the next frame.
  ASSERT_TRUE(SpinUntil([&] {
    path = dynamic_cast<Gtk::ToggleButton*>(ToolbarButton("Path"));
    return path != nullptr && !path->get_active();
  }));
  ASSERT_TRUE(path->activate_action(path->get_action_name()));
  if (!MapMenuOffers("Finish Measurement", x, y)) {
    Click(x - 80, y);
    Click(x, y - 60);
  }
  ASSERT_TRUE(MapMenuOffers("Finish Measurement", x, y));
  EXPECT_TRUE(Press(GDK_KEY_Escape));
  EXPECT_FALSE(MapMenuOffers("Finish Measurement", x, y));
}

TEST_F(PackagesTest, ArtThatDoesNotReadFallsBackToTheLabel) {
  std::ofstream(scratch_.Path("broken.svg")) << "not an image";
  EXPECT_FALSE(PackageIcon::CanLoad(scratch_.Path("broken.svg")));
  EXPECT_EQ(MakeIcon(scratch_.Path("missing.png")), nullptr);
  EXPECT_EQ(MakeIcon(scratch_.Path("art.pdf")), nullptr);
  EXPECT_EQ(MakeIcon(""), nullptr);
}

}  // namespace
}  // namespace peregrine
