// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// packages_test.cpp — overlay packages in the shown map window: the shipped
/// ones load, a package's SVG art reaches the toolbar and the layers panel,
/// and keys pressed on the map reach a package's editor. Needs a display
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
