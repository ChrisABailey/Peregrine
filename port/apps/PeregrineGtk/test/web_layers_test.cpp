// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.
/// web_layers_test.cpp — the Add Web Layer window over a fake service: no test
/// touches the network. Needs a display (run under xvfb-run).

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "fvkit/feature/feature_source.h"
#include "fvkit/feature/geojson.h"
#include "map_window.h"
#include "test/test_support.h"

namespace peregrine {
namespace {

using test::Drain;
using test::SpinUntil;

/// Every check button under `root`, in preorder.
void CheckButtons(Gtk::Widget& root, std::vector<Gtk::CheckButton*>* out) {
  if (auto* b = dynamic_cast<Gtk::CheckButton*>(&root)) out->push_back(b);
  for (Gtk::Widget* c = root.get_first_child(); c; c = c->get_next_sibling()) CheckButtons(*c, out);
}

/// Registers "gtk-web-test" for https://web.test/ URLs: "rivers", which opens
/// the rivers sample, and "missing", which does not open.
class WebLayersWindowTest : public test::DisplayTest {
 protected:
  void SetUp() override {
    test::DisplayTest::SetUp();
    if (IsSkipped()) return;
    fv::FeatureSourceDesc d;
    d.name = "gtk-web-test";
    d.matches = [](const std::string& spec) { return spec.rfind("https://web.test/", 0) == 0; };
    d.list = [this](const std::string& spec, std::vector<fv::FeatureSourceLayer>* out,
                    const std::atomic<bool>* cancel) {
      while (hold_.load() && !cancel->load())
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (cancel->load()) {
        cancelled_ = true;
        return fv::Status::Error(fv::kInterrupted, "cancelled");
      }
      if (spec.find("/broken") != std::string::npos)
        return fv::Status::Error(fv::kIoError, "HTTP 503 from web.test");
      for (const char* id : {"rivers", "missing"}) {
        fv::FeatureSourceLayer l;
        l.spec = std::string("https://web.test/api|layername=") + id;
        l.id = id;
        l.title = id;
        l.description = std::string("About ") + id;
        out->push_back(l);
      }
      return fv::Status::Ok();
    };
    d.open = [](const std::string& spec, fv::FeatureSourceResult* out) {
      if (spec.find("rivers") == std::string::npos)
        return fv::Status::Error(fv::kNotFound, "no such layer");
      std::shared_ptr<fv::MemoryFeatureLayer> layer;
      const fv::Status s = fv::ReadGeoJsonFile(FV_FEATURE_RIVERS, &layer);
      out->layer = layer;
      return s;
    };
    ASSERT_TRUE(fv::RegisterFeatureSource(d).ok());
    window_ = std::make_unique<MapWindow>();
    window_->present();
    ASSERT_TRUE(host().IsEnabled("overlay.add_web_layer"));
    window_->Execute("overlay.add_web_layer");
    ASSERT_TRUE(SpinUntil([&] { return web() != nullptr && web()->get_visible(); }));
  }

  void TearDown() override {
    if (window_) {
      hold_ = false;
      host().WaitForRender();
      window_.reset();
      Drain();
    }
    fv::UnregisterFeatureSource("gtk-web-test");
  }

  fv::desk::DeskHost& host() { return window_->host(); }
  AddWebLayerWindow* web() { return window_->add_web_layer_window(); }

  /// Types `url`, connects, and waits for the listing to finish.
  void List(const std::string& url) {
    web()->url_entry().set_text(url);
    web()->Connect();
    ASSERT_TRUE(SpinUntil([&] { return host().WebState() != 1 && web()->connect_button().get_sensitive(); }));
  }

  std::atomic<bool> hold_{false};
  std::atomic<bool> cancelled_{false};
  std::unique_ptr<MapWindow> window_;
};

TEST_F(WebLayersWindowTest, ListsTheServiceAndAddsTheTickedLayer) {
  hold_ = true;
  web()->url_entry().set_text("web.test/api");
  web()->Connect();
  EXPECT_FALSE(web()->connect_button().get_sensitive());
  EXPECT_EQ(web()->status_text(), "Connecting to https://web.test/api…");
  hold_ = false;
  ASSERT_TRUE(SpinUntil([&] { return web()->connect_button().get_sensitive(); }));
  EXPECT_EQ(web()->status_text(), "2 layers");
  EXPECT_FALSE(web()->add_button().get_sensitive());
  web()->selection()->set_selected(0);
  EXPECT_EQ(web()->description_text(), "About rivers");

  std::vector<Gtk::CheckButton*> checks;
  ASSERT_TRUE(SpinUntil([&] {
    checks.clear();
    CheckButtons(web()->view(), &checks);
    return checks.size() >= 2;
  }));
  const int layers = host().LayerCount();
  checks[0]->set_active(true);
  EXPECT_TRUE(host().WebLayerChosen(0));
  EXPECT_TRUE(web()->add_button().get_sensitive());
  checks[0]->set_active(false);
  EXPECT_FALSE(web()->add_button().get_sensitive());
  checks[0]->set_active(true);
  web()->AddLayers();
  EXPECT_FALSE(web()->get_visible());
  // The layer rows are re-read on the tick.
  EXPECT_TRUE(SpinUntil([&] { return host().LayerCount() == layers + 1; }));
  ASSERT_EQ(host().WebRecentCount(), 1);

  // Reopened, the window offers the service just added.
  web()->url_entry().set_text("");
  window_->Execute("overlay.add_web_layer");
  ASSERT_TRUE(SpinUntil([&] { return web()->get_visible(); }));
  EXPECT_EQ(web()->url_entry().get_text(), "https://web.test/api");
  EXPECT_TRUE(web()->recent_button().get_sensitive());
}

TEST_F(WebLayersWindowTest, ErrorsShowInTheStatusLineAndLeaveTheWindowUsable) {
  web()->url_entry().set_text("ftp://web.test/api");
  web()->Connect();
  EXPECT_NE(web()->status_text(), "");
  EXPECT_TRUE(web()->connect_button().get_sensitive());
  List("https://web.test/broken");
  EXPECT_EQ(web()->status_text(), "HTTP 503 from web.test");
  List("https://web.test/api");
  // A row activated alone replaces the ticks; this one does not open.
  host().SetWebLayerChosen(0, true);
  web()->AddOnly(1);
  EXPECT_FALSE(host().WebLayerChosen(0));
  EXPECT_TRUE(web()->get_visible());
  EXPECT_NE(web()->status_text().find("no such layer"), std::string::npos) << web()->status_text();
}

TEST_F(WebLayersWindowTest, ClosingStopsTheListing) {
  hold_ = true;
  web()->url_entry().set_text("https://web.test/api");
  web()->Connect();
  ASSERT_EQ(host().WebState(), 1);
  web()->close();
  ASSERT_TRUE(SpinUntil([&] { return !web()->get_visible(); }));
  EXPECT_EQ(host().WebState(), 0);
  EXPECT_TRUE(SpinUntil([&] { return cancelled_.load(); }));
  window_->Execute("overlay.add_web_layer");
  ASSERT_TRUE(SpinUntil([&] { return web()->get_visible(); }));
  EXPECT_TRUE(web()->connect_button().get_sensitive());
  EXPECT_EQ(web()->view().get_model()->get_selection()->get_size(), 0u);
}

}  // namespace
}  // namespace peregrine
