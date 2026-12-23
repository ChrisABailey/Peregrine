// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// ownship_test.cpp — the Ownship window over a GPX replay and the Moving Map
/// Feed dialog over an NMEA feed on the loopback interface. Needs a display
/// (run under xvfb-run).

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>

#include "map_window.h"
#include "test/test_support.h"

namespace peregrine {
namespace {

using test::Drain;
using test::Scratch;
using test::SpinUntil;

/// 2026-11-09T12:00:00Z, the first fix of the test ride.
constexpr double kStart = 1794225600;
/// The ride's length in seconds, one fix each.
constexpr int kLength = 600;

/// A UDP socket on the loopback interface, closed at the end of its scope.
struct UdpSocket {
  int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  ~UdpSocket() { ::close(fd); }
};

sockaddr_in Loopback(uint16_t port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons(port);
  return a;
}

/// A UDP port nothing listens on at the time of the call, or 0.
uint16_t FreeUdpPort() {
  UdpSocket s;
  sockaddr_in a = Loopback(0);
  socklen_t size = sizeof a;
  if (::bind(s.fd, reinterpret_cast<sockaddr*>(&a), size) != 0) return 0;
  if (::getsockname(s.fd, reinterpret_cast<sockaddr*>(&a), &size) != 0) return 0;
  return ntohs(a.sin_port);
}

/// Sends an RMC sentence for 32°30'N 80°15'W to `port`.
void SendFix(uint16_t port) {
  const std::string body = "GPRMC,120000.00,A,3230.0000,N,08015.0000,W,10.0,090.0,091126,,,A";
  unsigned sum = 0;
  for (char c : body) sum ^= static_cast<unsigned char>(c);
  char line[128];
  const int n = std::snprintf(line, sizeof line, "$%s*%02X\r\n", body.c_str(), sum);
  UdpSocket s;
  const sockaddr_in to = Loopback(port);
  ::sendto(s.fd, line, static_cast<size_t>(n), 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
}

class OwnshipWindowTest : public test::DisplayTest {
 protected:
  void SetUp() override {
    test::DisplayTest::SetUp();
    if (IsSkipped()) return;
    window_ = std::make_unique<MapWindow>();
    window_->present();
    ASSERT_TRUE(SpinUntil([&] { return window_->canvas().get_width() > 0; }));
  }

  void TearDown() override {
    if (!window_) return;
    host().WaitForRender();
    window_.reset();
    Drain();
  }

  fv::desk::DeskHost& host() { return window_->host(); }
  OwnshipWindow& ownship() { return *window_->ownship_window(); }

  void OpenRide() {
    const std::string path = scratch_.Path("ride.gpx");
    std::ofstream out(path);
    out << "<?xml version=\"1.0\"?>\n<gpx version=\"1.1\" creator=\"t\"><trk><trkseg>\n";
    for (int i = 0; i <= kLength; ++i) {
      char fix[128];
      std::snprintf(fix, sizeof fix,
                    "<trkpt lat=\"32.8\" lon=\"%.5f\"><time>2026-11-09T12:%02d:%02dZ</time></trkpt>\n",
                    -79.9 + i * 1e-4, i / 60, i % 60);
      out << fix;
    }
    out << "</trkseg></trk></gpx>\n";
    out.close();
    ASSERT_EQ(host().OpenOverlayFile(path), "");
  }

  void ShowOwnship() {
    window_->Execute("view.ownship");
    ASSERT_TRUE(SpinUntil(
        [&] { return window_->ownship_window() != nullptr && ownship().get_visible(); }));
  }

  /// The toolbar command drawn with DeskKit's icon `icon`, or "".
  std::string Tool(const std::string& icon) {
    CommandMenus menus(host(), [](const std::string&) {});
    menus.Rebuild();
    for (const ToolbarItem& item : menus.toolbar())
      if (item.icon == icon) return item.command;
    return std::string();
  }

  Scratch scratch_;
  std::unique_ptr<MapWindow> window_;
};

TEST_F(OwnshipWindowTest, WithoutAMovingMapTheTimeRowIsOff) {
  ShowOwnship();
  EXPECT_EQ(ownship().get_title(), "Ownship");
  EXPECT_FALSE(ownship().get_modal());
  EXPECT_EQ(ownship().status_text(), "No moving map");
  EXPECT_EQ(ownship().source_text(), "\u2014");
  for (Gtk::Widget* w : std::initializer_list<Gtk::Widget*>{
           &ownship().start_button(), &ownship().play_button(), &ownship().end_button(),
           &ownship().slider(), &ownship().rate()})
    EXPECT_FALSE(w->is_sensitive());
}

TEST_F(OwnshipWindowTest, TheTimeRowDrivesTheReplay) {
  OpenRide();
  ShowOwnship();
  EXPECT_EQ(ownship().status_text(), "Replay");
  EXPECT_TRUE(ownship().slider().is_sensitive());
  EXPECT_DOUBLE_EQ(ownship().slider().get_adjustment()->get_lower(), kStart);
  EXPECT_DOUBLE_EQ(ownship().slider().get_adjustment()->get_upper(), kStart + kLength);
  EXPECT_DOUBLE_EQ(ownship().slider().get_value(), kStart + kLength) << "a file opens on its last fix";
  const std::string last = ownship().position_text();

  g_signal_emit_by_name(ownship().start_button().gobj(), "clicked");
  EXPECT_DOUBLE_EQ(host().OwnshipPanel().clock_s, kStart);
  EXPECT_TRUE(SpinUntil([&] { return ownship().slider().get_value() == kStart; }));
  EXPECT_TRUE(SpinUntil([&] { return ownship().position_text() != last; }));

  ownship().slider().set_value(kStart + 90);
  EXPECT_DOUBLE_EQ(host().OwnshipPanel().clock_s, kStart + 90);
  EXPECT_TRUE(SpinUntil([&] { return ownship().clock_text() == host().OwnshipPanel().clock_text; }));

  g_signal_emit_by_name(ownship().end_button().gobj(), "clicked");
  EXPECT_DOUBLE_EQ(host().OwnshipPanel().clock_s, kStart + kLength);

  // Playing at 10× from the start; the window follows without seeking.
  g_signal_emit_by_name(ownship().start_button().gobj(), "clicked");
  ASSERT_TRUE(SpinUntil([&] { return ownship().slider().get_value() == kStart; }));
  int ten = -1;
  for (int i = 0; i < host().OwnshipRateCount(); ++i)
    if (host().OwnshipRateLabel(i).rfind("10", 0) == 0) ten = i;
  ASSERT_GE(ten, 0);
  ownship().rate().set_selected(static_cast<guint>(ten));
  EXPECT_EQ(host().OwnshipPanel().rate_index, ten);
  g_signal_emit_by_name(ownship().play_button().gobj(), "clicked");
  EXPECT_TRUE(host().OwnshipPanel().playing);
  EXPECT_TRUE(SpinUntil([&] { return ownship().slider().get_value() >= kStart + 5; }));
  EXPECT_EQ(ownship().play_button().get_tooltip_text().raw(), "Pause");
  EXPECT_EQ(ownship().rate_text(), host().OwnshipRateLabel(ten));
  g_signal_emit_by_name(ownship().play_button().gobj(), "clicked");
  EXPECT_FALSE(host().OwnshipPanel().playing);
  EXPECT_TRUE(SpinUntil([&] { return ownship().play_button().get_tooltip_text() == "Play"; }));
}

TEST_F(OwnshipWindowTest, ReloadingNeitherSeeksNorSetsTheRate) {
  OpenRide();
  host().SeekReplay(kStart + 90);
  host().SetOwnshipRate(1);
  int changes = 0;
  window_->canvas().signal_tick().connect([&](const fv::desk::HostTick& t) { changes += t.ownship_changed; });
  ASSERT_TRUE(SpinUntil([&] { return changes > 0; }));
  SpinUntil([] { return false; }, 0.2);

  // Filling the controls moves the slider's range past its first value and
  // selects a rate; a seek or a rate set by that would be a change here.
  changes = 0;
  ShowOwnship();
  ownship().Reload();
  SpinUntil([] { return false; }, 0.2);
  EXPECT_EQ(changes, 0);
  EXPECT_DOUBLE_EQ(host().OwnshipPanel().clock_s, kStart + 90);
  EXPECT_EQ(host().OwnshipPanel().rate_index, 1);
}

TEST_F(OwnshipWindowTest, ASpeedNotOfferedShowsItsLabel) {
  ShowOwnship();
  const std::string settings = scratch_.Path("settings.json");
  std::ofstream(settings) << "{\"version\": 1, \"values\": {\"ownship.playback_rate\": \"3\"}}\n";
  ASSERT_EQ(host().LoadSettings(settings), "");
  ASSERT_EQ(host().OwnshipPanel().rate_index, -1);
  ownship().Reload();
  EXPECT_EQ(ownship().rate_text(), host().OwnshipPanel().rate_label);
  EXPECT_EQ(host().OwnshipPanel().rate_index, -1);

  host().SetOwnshipRate(0);
  ownship().Reload();
  EXPECT_EQ(ownship().rate_text(), host().OwnshipRateLabel(0));
  EXPECT_EQ(ownship().rate().get_model()->get_n_items(), static_cast<guint>(host().OwnshipRateCount()));
}

TEST_F(OwnshipWindowTest, TheFeedDialogSwitchesTheEditedMapToUdp) {
  const uint16_t port = FreeUdpPort();
  ASSERT_NE(port, 0);
  window_->Execute("overlay.new.fv.movingmap");
  if (Tool("feed").empty()) window_->Execute("editor.mode.fv.movingmap");
  ASSERT_FALSE(Tool("feed").empty());
  window_->Execute(Tool("feed"));
  constexpr int kFeed = fv::desk::kOptionsFeed;
  ASSERT_TRUE(SpinUntil([&] { return window_->options_window(kFeed) != nullptr; }));
  OptionsWindow& feed = *window_->options_window(kFeed);
  EXPECT_EQ(feed.get_title(), "Moving Map Feed");
  EXPECT_FALSE(feed.apply_button().get_sensitive());

  auto* kind = dynamic_cast<Gtk::DropDown*>(feed.control("feed"));
  ASSERT_NE(kind, nullptr);
  kind->set_selected(2);  // nmea_udp
  feed.Set("nmea_port", std::to_string(port));
  EXPECT_TRUE(feed.apply_button().get_sensitive());
  ASSERT_TRUE(feed.Apply());
  EXPECT_FALSE(feed.apply_button().get_sensitive());

  ShowOwnship();
  EXPECT_EQ(ownship().status_text(), "Live");
  EXPECT_FALSE(ownship().slider().is_sensitive());
  const std::string before = ownship().position_text();
  // Repeated, since the receiver may not be listening yet at the first one.
  EXPECT_TRUE(SpinUntil([&] {
    SendFix(port);
    return ownship().position_text() != before &&
           ownship().position_text().find("32") != std::string::npos;
  })) << ownship().position_text();

  feed.close();
  EXPECT_FALSE(host().OptionsOpen(kFeed));
}

}  // namespace
}  // namespace peregrine
