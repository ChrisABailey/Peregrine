// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// map_info_test.cpp — the map's right-click menu and the Get Info window in
/// the shown map window, over the sample OpenStreetMap, CADRG and DTED data and
/// the C example's range rings. Needs a display (run under xvfb-run).

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "main_menu.h"
#include "map_window.h"
#include "test/test_support.h"

namespace fs = std::filesystem;

namespace peregrine {
namespace {

using test::Drain;
using test::Scratch;
using test::SpinUntil;

constexpr char kTiles[] = "OSM/kiawah.mbtiles";

/// A shown map window over a catalog of chosen sample data.
class MapInfoWindowTest : public test::DisplayTest {
 protected:
  void SetUp() override {
    test::DisplayTest::SetUp();
    if (IsSkipped()) return;
    if (const char* v = std::getenv("XDG_DATA_HOME")) data_home_ = v;
    setenv("XDG_DATA_HOME", scratch_.Path("data").c_str(), 1);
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
  double cx() { return window_->canvas().get_width() / 2.0; }
  double cy() { return window_->canvas().get_height() / 2.0; }

  /// The sample data entry `name`, or an empty path when it is absent.
  static fs::path Sample(const std::string& name) {
    const char* env = std::getenv("FVW_TESTDATA_DIR");
    const fs::path path = env ? fs::absolute(env) / name : fs::path();
    return fs::exists(path) ? path : fs::path();
  }

  /// Catalogs the sample data entry `name` ("dted/w081") alone and draws it at
  /// the position. The scan looks for each format in a folder of its name.
  void OpenData(const std::string& name, double lat, double lon, double scale) {
    const fs::path root = scratch_.dir / "maps", copy = root / name;
    fs::create_directories(copy.parent_path());
    fs::copy(Sample(name), copy, fs::copy_options::recursive);
    // Map Data Sources asks where to save the new catalog.
    host().SetRequestHandler(
        [](void* context) {
          auto& t = *static_cast<MapInfoWindowTest*>(context);
          t.host().AnswerPath(t.scratch_.Path("catalog.sqlite"));
          t.host().AnswerIndex(0);
        },
        this);
    window_->Execute("map.sources");
    host().SetRequestHandler(nullptr, nullptr);
    ASSERT_EQ(host().AddScanRoot(root.string()), "");
    ASSERT_EQ(host().GenerateCoverage(), "");
    ASSERT_TRUE(SpinUntil([&] { return !host().JobActive(); }, 120));
    window_->GoTo(lat, lon, scale);
    window_->canvas().RenderNow();
    Drain();
  }

  /// Emits a secondary press on the map widget, as a right click there does.
  void RightClick(double x, double y) {
    auto controllers = window_->canvas().observe_controllers();
    for (guint i = 0; i < controllers->get_n_items(); ++i) {
      auto item = controllers->get_object(i);
      if (!GTK_IS_GESTURE_CLICK(item->gobj())) continue;
      if (gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(item->gobj())) != GDK_BUTTON_SECONDARY) continue;
      g_signal_emit_by_name(item->gobj(), "pressed", 1, x, y);
      return;
    }
    ADD_FAILURE() << "the map widget has no right-click gesture";
  }

  /// The open map menu's item labels, a submenu's prefixed with '>'.
  std::vector<std::string> Labels() {
    std::vector<std::string> out;
    const Glib::RefPtr<Gio::MenuModel> model = window_->map_menu().get_menu_model();
    if (model) Walk(model, "", [&](const std::string& label, const std::string&) { out.push_back(label); });
    return out;
  }

  /// Activates the open map menu's item `label` (prefixed as in `Labels`).
  void Choose(const std::string& label) {
    std::string action;
    Walk(window_->map_menu().get_menu_model(), "",
         [&](const std::string& l, const std::string& a) { if (l == label) action = a; });
    ASSERT_NE(action, "") << label;
    window_->map_menu().popdown();
    ASSERT_TRUE(window_->map_menu().activate_action(action));
    Drain();
  }

  ItemInfoWindow* info() { return window_->item_info_window(); }
  bool InfoShown(const std::string& title) {
    return SpinUntil([&] {
      return info() && info()->get_visible() && info()->get_title().raw() == "Info \u2014 " + title;
    }, 3);
  }

  /// The text of every label in the Get Info window, in order.
  std::vector<std::string> Texts() {
    std::vector<std::string> out;
    for (Gtk::Widget* w = info()->grid().get_first_child(); w; w = w->get_next_sibling())
      if (auto* l = dynamic_cast<Gtk::Label*>(w)) out.push_back(l->get_text());
    return out;
  }
  bool Shows(const std::string& text) {
    for (const std::string& t : Texts())
      if (t == text) return true;
    return false;
  }

  std::string data_home_;
  Scratch scratch_;
  std::unique_ptr<MapWindow> window_;

 private:
  template <typename Visit>
  static void Walk(const Glib::RefPtr<Gio::MenuModel>& model, const std::string& prefix, Visit visit) {
    for (int i = 0; i < model->get_n_items(); ++i) {
      auto text = [&](Gio::MenuModel::Attribute a) {
        const Glib::VariantBase v = model->get_item_attribute(i, a, Glib::VARIANT_TYPE_STRING);
        return v ? Glib::VariantBase::cast_dynamic<Glib::Variant<Glib::ustring>>(v).get().raw() : std::string();
      };
      const std::string label = text(Gio::MenuModel::Attribute::LABEL);
      if (!label.empty()) visit(prefix + label, text(Gio::MenuModel::Attribute::ACTION));
      if (auto s = model->get_item_link(i, Gio::MenuModel::Link::SECTION)) Walk(s, prefix, visit);
      if (auto s = model->get_item_link(i, Gio::MenuModel::Link::SUBMENU)) Walk(s, prefix + ">", visit);
    }
  }
};

TEST_F(MapInfoWindowTest, NothingUnderThePointerOpensNoMenu) {
  RightClick(cx(), cy());
  EXPECT_FALSE(window_->map_menu().get_visible());
  // Events over the menu must not bubble to the map.
  EXPECT_FALSE(window_->map_menu().is_ancestor(window_->canvas()));
  EXPECT_EQ(info(), nullptr);
}

TEST_F(MapInfoWindowTest, OpenStreetMapListsTheFeaturesAndTheTileSet) {
  if (Sample(kTiles).empty()) GTEST_SKIP() << "FVW_TESTDATA_DIR has no Kiawah tiles";
  ASSERT_NO_FATAL_FAILURE(OpenData(kTiles, 32.61, -80.07, 25000));
  RightClick(cx(), cy());
  ASSERT_TRUE(window_->map_menu().get_visible());
  ASSERT_EQ(Labels(), std::vector<std::string>{"OpenStreetMap Info\u2026"});
  Choose("OpenStreetMap Info\u2026");
  ASSERT_TRUE(SpinUntil([&] { return info() && info()->get_visible(); }));
  const std::vector<std::string> texts = Texts();
  ASSERT_FALSE(texts.empty());
  EXPECT_EQ(texts.front(), "Location");
  EXPECT_TRUE(Shows("Map frame: kiawah.mbtiles"));
  // The rows outgrow the window, which scrolls rather than growing with them.
  EXPECT_LT(info()->get_height(), 600);
  auto scroll = info()->scroll().get_vadjustment();
  ASSERT_TRUE(SpinUntil([&] { return scroll->get_upper() > scroll->get_page_size(); }, 3));

  // Another Get Info reloads the same window from the top.
  scroll->set_value(20);
  ItemInfoWindow* first = info();
  RightClick(cx() + 5, cy());
  Choose("OpenStreetMap Info\u2026");
  EXPECT_TRUE(SpinUntil([&] { return scroll->get_value() == 0; }, 3));
  EXPECT_EQ(info(), first);
}

TEST_F(MapInfoWindowTest, ARangeRingAndTheMapShareASubmenu) {
  if (Sample(kTiles).empty()) GTEST_SKIP() << "FVW_TESTDATA_DIR has no Kiawah tiles";
  const fv::desk::HostInstallOutcome o = host().InstallPackage(FV_RANGERINGS_PGPKG);
  ASSERT_EQ(o.error, "");
  ASSERT_NO_FATAL_FAILURE(OpenData(kTiles, 32.61, -80.07, 25000));
  window_->Execute("overlay.new.com.example.rangerings.rings");
  window_->canvas().RenderNow();
  // A click with the package's editor puts the centre there.
  host().PointerDown(cx(), cy());
  host().PointerUp(cx(), cy());
  RightClick(cx(), cy());
  const std::vector<std::string> labels = Labels();
  ASSERT_GE(labels.size(), 3u);
  const std::vector<std::string> tail(labels.end() - 3, labels.end());
  EXPECT_EQ(tail[0], "Get Info");
  EXPECT_EQ(tail[1].rfind(">Ring Centre", 0), 0u) << tail[1];
  EXPECT_EQ(tail[2], ">OpenStreetMap\u2026");
  Choose(tail[1]);
  EXPECT_TRUE(InfoShown("Range Rings"));
  EXPECT_TRUE(Shows("Spacing"));
  RightClick(cx(), cy());
  Choose(tail[2]);
  EXPECT_TRUE(SpinUntil([&] { return Shows("Map frame: kiawah.mbtiles"); }, 3));
}

TEST_F(MapInfoWindowTest, ADtedFrameShowsItsHeader) {
  if (Sample("dted/w081/n32.dt1").empty()) GTEST_SKIP() << "FVW_TESTDATA_DIR has no DTED";
  ASSERT_NO_FATAL_FAILURE(OpenData("dted/w081", 32.5, -80.5, 500000));
  RightClick(cx(), cy());
  const std::vector<std::string> labels = Labels();
  ASSERT_FALSE(labels.empty());
  Choose(labels.back());
  ASSERT_TRUE(SpinUntil([&] { return info() && info()->get_visible(); }));
  EXPECT_TRUE(Shows("Map frame: n32.dt1"));
}

}  // namespace
}  // namespace peregrine
