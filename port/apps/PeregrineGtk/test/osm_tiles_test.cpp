// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// osm_tiles_test.cpp — an OpenStreetMap tile build in the shown map window:
/// its progress and Cancel in the status bar, the Default button of a file
/// that ships with the app, and the question after another file is applied.
/// A shell script stands in for tilemaker. Needs a display (run under
/// xvfb-run).

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#include "dialogs.h"
#include "map_window.h"
#include "test/test_support.h"

namespace fs = std::filesystem;

namespace peregrine {
namespace {

using test::Drain;
using test::Scratch;
using test::SpinUntil;

constexpr int kMap = fv::desk::kOptionsMap;
constexpr char kProfileKey[] = "osm_tiles.profile";

std::string Varint(uint64_t v) {
  std::string out;
  for (; v >= 0x80; v >>= 7) out.push_back(static_cast<char>((v & 0x7f) | 0x80));
  out.push_back(static_cast<char>(v));
  return out;
}

/// A protobuf length-delimited field.
std::string Bytes(int field, const std::string& value) {
  return Varint(static_cast<uint64_t>(field) << 3 | 2) + Varint(value.size()) + value;
}

/// An .osm.pbf of one header block, whose bounding box is all the catalog reads.
void WriteHeaderOnlyPbf(const std::string& path) {
  std::string bbox;
  int field = 1;
  for (const double degrees : {-80.2, -80.0, 32.7, 32.5}) {  // left, right, top, bottom
    const int64_t nano = static_cast<int64_t>(degrees * 1e9);
    bbox += Varint(static_cast<uint64_t>(field++) << 3) +
            Varint(static_cast<uint64_t>(nano) << 1 ^ static_cast<uint64_t>(nano >> 63));
  }
  const std::string blob =
      Bytes(1, Bytes(1, bbox) + Bytes(4, "OsmSchema-V0.6") + Bytes(4, "DenseNodes"));
  const std::string header = Bytes(1, "OSMHeader") + Varint(3 << 3) + Varint(blob.size());
  const char length[4] = {0, 0, 0, static_cast<char>(header.size())};
  std::ofstream(path, std::ios::binary) << std::string(length, 4) << header << blob;
}

/// The question on screen, or null.
ChoiceDialog* ShownQuestion() {
  for (Gtk::Window* w : Gtk::Window::list_toplevels())
    if (auto* d = dynamic_cast<ChoiceDialog*>(w); d && d->get_visible()) return d;
  return nullptr;
}

/// Presses button `index` of the next question, which runs a nested loop.
void AnswerNextQuestion(int index, int* asked) {
  Glib::signal_timeout().connect(
      [index, asked] {
        ChoiceDialog* d = ShownQuestion();
        if (!d) return true;
        ++*asked;
        d->Respond(index);
        return false;
      },
      5);
}

/// A shown map window with a catalog over one `.osm.pbf` that has no tiles, and
/// a tilemaker that never finishes by itself.
class OsmTilesWindowTest : public test::DisplayTest {
 protected:
  void SetUp() override {
    test::DisplayTest::SetUp();
    if (IsSkipped()) return;
    fs::create_directories(osm_);
    WriteHeaderOnlyPbf((osm_ / "tiny.osm.pbf").string());
    const std::string tilemaker = scratch_.Path("tilemaker");
    std::ofstream(tilemaker) << "#!/bin/sh\nexec sleep 60\n";
    fs::permissions(tilemaker, fs::perms::owner_all);

    window_ = std::make_unique<MapWindow>();
    window_->present();
    ASSERT_TRUE(SpinUntil([&] { return window_->canvas().get_width() > 0; }));
    host().SetPackTilemaker(tilemaker);
    host().SetOsmTileProfile(std::string());
    host().TakeOsmTileFilesChange();
    host().SetRequestHandler(
        [](void* context) {
          auto& t = *static_cast<OsmTilesWindowTest*>(context);
          t.host().AnswerPath(t.scratch_.Path("catalog.sqlite"));
          t.host().AnswerIndex(0);
        },
        this);
    window_->Execute("map.sources");
    host().SetRequestHandler(nullptr, nullptr);
    ASSERT_EQ(host().AddScanRoot(scratch_.Path("data")), "");
  }

  void TearDown() override {
    if (!window_) return;
    host().CancelJob();
    EXPECT_TRUE(SpinUntil([&] { return !host().JobActive(); }));
    // The settings file is shared by the binary's tests.
    host().SetPackTilemaker(std::string());
    host().SetOsmTileProfile(std::string());
    window_.reset();
    Drain();
  }

  fv::desk::DeskHost& host() { return window_->host(); }

  bool WaitForTileBuild() {
    return SpinUntil([&] {
      return host().JobIsOsmTiles() && window_->job_row().get_visible() &&
             window_->job_label().get_text() == "Building OSM tiles: tiny (1 of 1)";
    });
  }

  /// Opens Map Options at the page with the tile profile.
  OptionsWindow* OpenTileOptions() {
    window_->Execute("map.options");
    if (!SpinUntil([&] { return window_->options_window(kMap) && host().OptionsOpen(kMap); })) return nullptr;
    OptionsWindow* options = window_->options_window(kMap);
    for (int p = 0; p < host().OptionsPageCount(kMap); ++p) {
      options->SelectPage(p);
      if (options->control(kProfileKey)) return options;
    }
    return nullptr;
  }

  /// A profile under another name than the shipped one.
  std::string CustomProfile() {
    const std::string path = scratch_.Path("mine.lua");
    std::ofstream(path) << "-- mine\n";
    return path;
  }

  Scratch scratch_;
  fs::path osm_ = scratch_.dir / "data/OSM";
  std::unique_ptr<MapWindow> window_;
};

TEST_F(OsmTilesWindowTest, ABuildShowsInTheStatusBarAndCancelLeavesNothing) {
  const int height = window_->canvas().get_height();
  ASSERT_EQ(host().GenerateCoverage(), "");
  ASSERT_TRUE(WaitForTileBuild()) << window_->job_label().get_text() << host().TakeNotice();
  EXPECT_EQ(window_->job_dialog(), nullptr) << "the scan's dialog would block the map";
  Drain();
  EXPECT_TRUE(SpinUntil([&] { return window_->job_row().get_first_child()->get_width() == 80; }))
      << "the bar takes the room of the text beside it";
  EXPECT_EQ(window_->canvas().get_height(), height) << "the row makes the status bar taller";

  // The map still moves.
  window_->GoTo(32.6, -80.1, 50000);
  EXPECT_NEAR(host().CenterLat(), 32.6, 1e-6);
  EXPECT_TRUE(host().JobActive());

  gtk_widget_activate(GTK_WIDGET(window_->job_cancel().gobj()));
  ASSERT_TRUE(SpinUntil([&] { return !window_->job_row().get_visible(); }));
  EXPECT_FALSE(host().JobActive());
  int files = 0;
  for (const auto& e : fs::directory_iterator(osm_)) {
    ++files;
    EXPECT_EQ(e.path().filename(), "tiny.osm.pbf");
  }
  EXPECT_EQ(files, 1);
}

TEST_F(OsmTilesWindowTest, ADefaultButtonGoesBackToTheShippedFile) {
  OptionsWindow* options = OpenTileOptions();
  ASSERT_NE(options, nullptr);
  Gtk::Widget* row = options->control(kProfileKey);
  auto* entry = dynamic_cast<Gtk::Entry*>(row->get_first_child());
  auto* button = dynamic_cast<Gtk::Button*>(row->get_last_child());
  ASSERT_NE(entry, nullptr);
  ASSERT_NE(button, nullptr);
  EXPECT_EQ(button->get_label(), "Default");
  EXPECT_EQ(entry->get_placeholder_text(), "Default");

  options->Set(kProfileKey, CustomProfile());
  EXPECT_EQ(entry->get_text().raw(), CustomProfile());
  gtk_widget_activate(GTK_WIDGET(button->gobj()));
  ASSERT_TRUE(SpinUntil([&] { return entry->get_text().empty(); }));

  // A path without a shipped file has Choose… alone.
  auto* program = options->control("osm_tiles.tilemaker");
  ASSERT_NE(program, nullptr);
  EXPECT_EQ(dynamic_cast<Gtk::Button*>(program->get_last_child())->get_label(), "Choose…");
  options->close();
}

TEST_F(OsmTilesWindowTest, AnotherProfileAsksBeforeRebuilding) {
  ASSERT_EQ(host().GenerateCoverage(), "");
  ASSERT_TRUE(WaitForTileBuild());
  host().CancelJob();
  ASSERT_TRUE(SpinUntil([&] { return !host().JobActive(); }));

  // Later: applied, and nothing is built.
  int asked = 0;
  OptionsWindow* options = OpenTileOptions();
  ASSERT_NE(options, nullptr);
  options->Set(kProfileKey, CustomProfile());
  AnswerNextQuestion(0, &asked);
  EXPECT_TRUE(options->Apply());
  EXPECT_EQ(asked, 1);
  EXPECT_EQ(host().OsmTileProfile(), CustomProfile());
  EXPECT_FALSE(host().JobActive());

  // Yes, from OK: the build starts and the window closes.
  options->Set(kProfileKey, std::string());
  AnswerNextQuestion(1, &asked);
  options->Ok();
  EXPECT_EQ(asked, 2);
  EXPECT_FALSE(options->get_visible());
  EXPECT_EQ(host().OsmTileProfile(), "");
  EXPECT_TRUE(WaitForTileBuild());
}

}  // namespace
}  // namespace peregrine
