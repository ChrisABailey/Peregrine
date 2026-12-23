// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// DeskHost: frames reach the shell, input reaches the view, a keyboard step
// keeps the position under the cursor, overlays draw over a cached base map
// and a newer request interrupts an older render.

#include "fv_desk_host.h"

#include <gtest/gtest.h>

#include <algorithm>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <thread>
#include <vector>

#include "fv_desk_catalog_build.h"
#include "fv_desk_feature_form.h"
#include "fv_desk_query.h"
#include "fv_desk_layer_properties.h"
#include "fv_desk_user_settings.h"
#include "fv_desk_vector_map.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/formats/dted.h"
#include "fvkit/formats/dted_shaded.h"
#include "fvkit/formats/registry.h"
#include "fv_road_graph.h"
#include "fv_route_overlay.h"
#include "scratch.h"
#include "stub_formats.h"

using fv::GeoRect;
using fv::desk::DeskHost;
using fv::desk::FramePlacement;
using fv::desk::HostTick;
using fv::desk::test::Frame;
using fv::desk::test::Scratch;
using fv::desk::test::StubFrames;
using fv::desk::test::StubRasterReads;

namespace {

/// Releases the host at scope exit.
struct HostRef {
  DeskHost* host = DeskHost::Create();
  ~HostRef() { fv_desk_host_release(host); }
  DeskHost* operator->() { return host; }
};

/// Points peregrine.ini lookup at an empty file for the scope, so LoadSettings
/// reads nothing from the machine running the test.
struct EmptyIni {
  explicit EmptyIni(const Scratch& dir) {
    const std::string path = dir.Path("peregrine.ini");
    std::FILE* f = std::fopen(path.c_str(), "w");
    if (f != nullptr) std::fclose(f);
    setenv("FVW_SETTINGS", path.c_str(), 1);
  }
  ~EmptyIni() { unsetenv("FVW_SETTINGS"); }
};

/// The index of the options page holding `key`, or -1.
int PageWith(DeskHost* h, int kind, const std::string& key) {
  for (int p = 0; p < h->OptionsPageCount(kind); ++p)
    for (int f = 0; f < h->OptionsFieldCount(kind, p); ++f)
      if (std::string(h->OptionsFieldAt(kind, p, f).key) == key) return p;
  return -1;
}

/// One tick, ignoring what changed.
void Tick(DeskHost* host) { (void)host->Tick(); }

/// Ticks until the worker has delivered the frame for the current view.
HostTick Settle(DeskHost* host) {
  HostTick t = host->Tick();
  host->WaitForRender();
  const HostTick u = host->Tick();
  t.new_frame |= u.new_frame;
  t.redraw |= u.redraw;
  t.status_changed |= u.status_changed;
  return t;
}

TEST(DeskHost, DeliversAFrameAtThePixelSize) {
  HostRef h;
  EXPECT_FALSE(h->HasFrame());
  EXPECT_EQ(h->FramePixels(), nullptr);
  // No surface yet: nothing is requested.
  h->Tick();
  h->WaitForRender();
  EXPECT_FALSE(h->Tick().new_frame);

  h->Resize(200, 100, 2.0, 0.25);
  const HostTick t = Settle(h.host);
  EXPECT_TRUE(t.new_frame);
  EXPECT_TRUE(t.redraw);
  ASSERT_TRUE(h->HasFrame());
  EXPECT_EQ(h->FrameWidth(), 400);
  EXPECT_EQ(h->FrameHeight(), 200);
  EXPECT_DOUBLE_EQ(h->FrameDisplayScale(), 2.0);
  ASSERT_NE(h->FramePixels(), nullptr);
  // No catalog: an opaque black ground.
  EXPECT_EQ(h->FramePixels()[0], 0);
  EXPECT_EQ(h->FramePixels()[3], 255);
  std::vector<uint8_t> copy(400 * 200 * 4, 7);
  EXPECT_FALSE(h->CopyFrame(copy.data(), copy.size() - 1));
  ASSERT_TRUE(h->CopyFrame(copy.data(), copy.size()));
  EXPECT_EQ(copy[0], 0);
  EXPECT_EQ(copy[3], 255);

  // The frame was drawn for the live view, so it sits where it is.
  FramePlacement p = h->Placement();
  ASSERT_TRUE(p.valid);
  EXPECT_NEAR(p.a, 1.0, 1e-9);
  EXPECT_NEAR(p.tx, 0.0, 1e-6);

  // Nothing changed: no new request and no new frame.
  const HostTick idle = Settle(h.host);
  EXPECT_FALSE(idle.new_frame);
  EXPECT_FALSE(idle.redraw);

  // A drag moves the placement before the next frame arrives. Read before the
  // tick: the tick requests a pan band, which can be delivered within it.
  h->PointerDown(100, 50);
  h->PointerDrag(130, 40);
  p = h->Placement();
  ASSERT_TRUE(p.valid);
  EXPECT_NEAR(p.tx, 30.0, 0.5);
  EXPECT_NEAR(p.ty, -10.0, 0.5);
  EXPECT_TRUE(h->Tick().redraw);
  h->PointerUp(130, 40);
  EXPECT_TRUE(Settle(h.host).new_frame);
  EXPECT_NEAR(h->Placement().tx, 0.0, 1e-6);
}

TEST(DeskHost, ADragDrawsABandAndSettlesOnTheScreen) {
  HostRef h;
  // A frozen clock: on a loaded machine the moves would otherwise read as a
  // fast pan, which leads the band and flings on release.
  h->SetClock([] { return 1.0; });
  h->Resize(200, 100, 1.0, 0.25);
  ASSERT_TRUE(Settle(h.host).new_frame);
  ASSERT_EQ(h->FrameWidth(), 200);

  // The first move of a drag asks for a frame a quarter larger on each side.
  h->PointerDown(100, 50);
  h->PointerDrag(110, 50);
  ASSERT_TRUE(Settle(h.host).new_frame);
  EXPECT_EQ(h->FrameWidth(), 300);
  EXPECT_EQ(h->FrameHeight(), 150);
  EXPECT_NEAR(h->Placement().tx, -50.0, 0.5);
  EXPECT_NEAR(h->Placement().ty, -25.0, 0.5);

  // While the band covers the screen, moving on draws nothing.
  const uint64_t drawn = h->FramesRendered();
  h->PointerDrag(130, 40);
  EXPECT_TRUE(h->Tick().redraw);
  h->WaitForRender();
  EXPECT_EQ(h->FramesRendered(), drawn);
  EXPECT_NEAR(h->Placement().tx, -30.0, 0.5);

  // Released without a fling: the screen is drawn exactly.
  h->PointerUp(130, 40);
  ASSERT_TRUE(Settle(h.host).new_frame);
  EXPECT_EQ(h->FrameWidth(), 200);
  EXPECT_NEAR(h->Placement().tx, 0.0, 1e-6);
}

TEST(DeskHost, StatusReportsScaleAndCursor) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  EXPECT_EQ(h->StatusMessage(), "No map data in the catalog");
  EXPECT_EQ(h->StatusScale(), "1:10,000,000");
  EXPECT_EQ(h->StatusPosition(), "");
  h->Tick();
  // The view centre is (0, 0); one point left of it is west.
  h->Hover(99.5 - 1, 49.5);
  EXPECT_TRUE(h->Tick().status_changed);
  const std::string pos = h->StatusPosition();
  EXPECT_NE(pos.find("00\xC2\xB0" "00.000' N"), std::string::npos) << pos;
  EXPECT_NE(pos.find("' W"), std::string::npos) << pos;
  h->HoverExit();
  EXPECT_EQ(h->StatusPosition(), "");
}

TEST(DeskHost, OpenCatalogReportsAMissingFile) {
  HostRef h;
  EXPECT_NE(h->OpenCatalog("/nonexistent/catalog.sqlite"), "");
  EXPECT_EQ(h->CatalogPath(), "");
  EXPECT_NE(h->Execute("no.such.command"), "");
}

class DeskHostStub : public ::testing::Test {
 protected:
  void SetUp() override {
    fv::ClearFormatRegistryForTest();
    // Three nested raster series. GNC sets the data centre, (32.5, -80); the
    // finer two reach the north-west, where the step tests put the cursor.
    StubFrames()["cadrg"] = {
        Frame("gnc", GeoRect{{28, -84}, {37, -76}}, "GNC", 5e6),
        Frame("jnc", GeoRect{{31, -83}, {35, -78}}, "JNC", 2e6),
        Frame("tpc", GeoRect{{32, -82.5}, {34, -79}}, "TPC", 5e5),
    };
    ASSERT_TRUE(fv::desk::test::RegisterStubFormat("cadrg").ok());
  }
  void TearDown() override { fv::ClearFormatRegistryForTest(); }

  std::string MakeCatalog(Scratch& dir) {
    const std::string path = dir.Path("catalog.sqlite");
    fv::Catalog cat;
    EXPECT_TRUE(cat.Open(path).ok());
    int64_t src = 0;
    int added = 0;
    EXPECT_TRUE(cat.AddDataSource("/stub/cadrg", "cadrg", 0, &src).ok());
    EXPECT_TRUE(cat.Scan(src, &added).ok());
    return path;
  }
};

TEST_F(DeskHostStub, OpeningACatalogCentresOnItsData) {
  Scratch dir;
  const std::string path = MakeCatalog(dir);
  HostRef h;
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  EXPECT_EQ(h->CatalogPath(), path);
  // Recentred on the union of the frames and settled on a series there.
  EXPECT_EQ(h->StatusProduct().rfind("cadrg ", 0), 0u) << h->StatusProduct();
  EXPECT_EQ(h->StatusMessage(), "");
  // The stub format cannot draw, but the frame still arrives.
  EXPECT_TRUE(Settle(h.host).new_frame);
}

TEST_F(DeskHostStub, GoToChoosesTheSeriesNearestTheScale) {
  Scratch dir;
  const std::string path = MakeCatalog(dir);
  HostRef h;
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(33, -80, 6e5);
  EXPECT_EQ(h->StatusProduct(), "cadrg TPC");
  EXPECT_EQ(h->StatusScale(), "1:500,000");
  EXPECT_NEAR(h->CenterLat(), 33, 1e-9);
  EXPECT_NEAR(h->CenterLon(), -80, 1e-9);
  EXPECT_DOUBLE_EQ(h->ScaleDenom(), 5e5);
  // Outside TPC and JNC only GNC is left.
  h->GoTo(29, -77, 6e5);
  EXPECT_EQ(h->StatusProduct(), "cadrg GNC");
}

TEST_F(DeskHostStub, PageUpAtACornerStepsTheMapUnderTheCursor) {
  Scratch dir;
  const std::string path = MakeCatalog(dir);
  HostRef h;
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  ASSERT_EQ(h->Execute("map.zoom_out"), "");
  ASSERT_EQ(h->Execute("map.zoom_out"), "");
  ASSERT_EQ(h->StatusProduct(), "cadrg GNC");

  // Near the upper-left corner, about (33.7, -82.1): inside JNC and TPC.
  h->Hover(40, 30);
  const std::string before = h->StatusPosition();
  h->Step(+1);
  EXPECT_EQ(h->StatusProduct(), "cadrg JNC");
  EXPECT_EQ(h->StatusScale(), "1:2,000,000");
  EXPECT_EQ(h->StatusPosition(), before);
  h->Step(+1);
  EXPECT_EQ(h->StatusProduct(), "cadrg TPC");
  EXPECT_EQ(h->StatusPosition(), before);
  // Past the finest series the raster ladder stops and says so.
  h->Step(+1);
  EXPECT_EQ(h->StatusProduct(), "cadrg TPC");
  EXPECT_EQ(h->StatusMessage(), "No further map at this point");
}

// MARK: Menus, questions and jobs

using fv::desk::HostMenuEntry;
using fv::desk::HostRequest;

/// The entry for `id` in the flattened menu bar; kind is kMenuSeparator
/// when absent.
HostMenuEntry MenuEntry(DeskHost* h, const std::string& id) {
  for (int i = 0; i < h->MenuEntryCount(); ++i) {
    const HostMenuEntry e = h->MenuEntryAt(i);
    if (e.id == id) return e;
  }
  return HostMenuEntry();
}

TEST(DeskHost, MenusFlattenInPreorderWithShortcuts) {
  HostRef h;
  std::vector<std::string> tops;
  int projections = 0;
  bool in_projection = false;
  for (int i = 0; i < h->MenuEntryCount(); ++i) {
    const HostMenuEntry e = h->MenuEntryAt(i);
    if (e.kind == fv::desk::kMenuTop) {
      EXPECT_EQ(e.depth, 0);
      tops.push_back(e.label);
    }
    if (e.depth <= 1) in_projection = e.kind == fv::desk::kMenuSubmenu && e.label == "Projection";
    if (in_projection && e.kind == fv::desk::kMenuCommand) {
      EXPECT_EQ(e.depth, 2);
      ++projections;
    }
  }
  EXPECT_EQ(tops, (std::vector<std::string>{"File", "Edit", "View", "Map", "Overlay", "Tools"}));
  EXPECT_EQ(projections, 5);

  const HostMenuEntry save = MenuEntry(h.host, "file.save");
  EXPECT_EQ(save.kind, fv::desk::kMenuCommand);
  EXPECT_EQ(save.depth, 1);
  EXPECT_EQ(save.key, "S");
  EXPECT_EQ(save.modifiers, unsigned{fv::desk::kHostPrimary});
  const HostMenuEntry save_as = MenuEntry(h.host, "file.save_as");
  EXPECT_EQ(save_as.modifiers, unsigned{fv::desk::kHostPrimary | fv::desk::kHostShift});
  EXPECT_EQ(MenuEntry(h.host, "map.zoom_in").key, "=");

  EXPECT_FALSE(h->IsEnabled("file.save"));  // no file overlay
  EXPECT_TRUE(h->IsEnabled("map.zoom_in"));
  int checked = 0;
  for (int i = 0; i < h->MenuEntryCount(); ++i) {
    const std::string id = h->MenuEntryAt(i).id;
    if (id.rfind("map.projection.", 0) == 0) checked += h->IsChecked(id);
  }
  EXPECT_EQ(checked, 1);

  // Zoom and recenter stay in the Map menu; the toolbar holds the editors.
  ASSERT_GE(h->ToolbarEntryCount(), 1);
  for (int i = 0; i < h->ToolbarEntryCount(); ++i) {
    const HostMenuEntry e = h->ToolbarEntryAt(i);
    EXPECT_EQ(e.depth, 0);
    EXPECT_NE(e.id, "map.zoom_in");
    EXPECT_NE(e.id, "map.zoom_out");
    EXPECT_NE(e.id, "map.recenter");
  }
  // The layers and magnifier toggles, a gap, then the editor modes.
  EXPECT_EQ(h->ToolbarEntryAt(0).id, "overlay.layers_panel");
  EXPECT_EQ(h->ToolbarEntryAt(1).id, "map.magnifier");
  EXPECT_TRUE(h->ToolbarEntryAt(1).checkable);
  EXPECT_EQ(h->ToolbarEntryAt(2).kind, fv::desk::kMenuSeparator);
  EXPECT_EQ(h->ToolbarEntryAt(3).id.rfind("editor.mode.", 0), 0u);
  EXPECT_TRUE(h->ToolbarEntryAt(3).checkable);
  for (int i = 0; i < h->MenuEntryCount(); ++i) {
    const HostMenuEntry e = h->MenuEntryAt(i);
    if (e.id.rfind("map.projection.", 0) == 0) EXPECT_TRUE(e.checkable) << e.id;
  }
  EXPECT_FALSE(save.checkable);
}

/// What the test's request handler saw and how it answers.
struct Answers {
  DeskHost* host = nullptr;
  std::vector<HostRequest> asked;
  std::vector<std::vector<std::string>> items;
  std::string path;  ///< answered to choosers; "" cancels
  std::string directory;
};

void Answer(void* context) {
  Answers& a = *static_cast<Answers*>(context);
  const HostRequest r = a.host->PendingRequest();
  a.asked.push_back(r);
  std::vector<std::string> labels;
  for (int i = 0; i < r.item_count; ++i)
    labels.push_back(a.host->RequestItemLabel(i) + "|" + a.host->RequestItemPattern(i));
  a.items.push_back(labels);
  if (r.kind == fv::desk::kRequestChooseDirectory) {
    if (!a.directory.empty()) a.host->AnswerPath(a.directory);
  } else if (!a.path.empty()) {
    a.host->AnswerPath(a.path);
    a.host->AnswerIndex(0);
  }
}

TEST(DeskHost, QuestionsReachTheRequestHandler) {
  Scratch dir;
  HostRef h;
  // Without a handler a question is a cancel.
  EXPECT_EQ(h->Execute("file.open_workspace"), "");
  EXPECT_EQ(h->TakeError(), "");

  Answers a;
  a.host = h.host;
  h->SetRequestHandler(&Answer, &a);
  EXPECT_EQ(h->Execute("file.open_workspace"), "");
  ASSERT_EQ(a.asked.size(), 1u);
  EXPECT_EQ(a.asked[0].kind, fv::desk::kRequestChooseOpen);
  EXPECT_EQ(a.items[0], std::vector<std::string>{"Peregrine Workspace (*.fvws)|*.fvws"});
  EXPECT_EQ(h->PendingRequest().kind, fv::desk::kRequestNone);

  // An answered path flows on: this one does not exist, so loading fails.
  a.path = dir.Path("missing.fvws");
  EXPECT_EQ(h->Execute("file.open_workspace"), "");
  EXPECT_NE(h->TakeError(), "");

  // Save Workspace asks for a save spec and writes there.
  a.path = dir.Path("saved.fvws");
  EXPECT_EQ(h->Execute("file.save_workspace"), "");
  EXPECT_EQ(a.asked.back().kind, fv::desk::kRequestChooseSave);
  EXPECT_EQ(a.asked.back().suggested_name, "Untitled.fvws");
  EXPECT_TRUE(std::filesystem::exists(a.path));
  h->SetRequestHandler(nullptr, nullptr);
}

TEST(DeskHost, QuitIsRequestedOnceEverythingIsClosed) {
  HostRef h;
  EXPECT_FALSE(h->QuitRequested());
  EXPECT_EQ(h->Execute("app.quit"), "");
  EXPECT_TRUE(h->QuitRequested());
}

TEST(DeskHost, TheEncPageImportsAFolderThroughItsButton) {
  const char* data = std::getenv("FVW_TESTDATA_DIR");
  if (data == nullptr || !std::filesystem::exists(std::string(data) + "/enc/US4SC1BO"))
    GTEST_SKIP() << "testdata/enc not present";
  Scratch dir;
  EmptyIni ini(dir);
  const std::filesystem::path src = dir.Path("SC/ENC_ROOT/US4SC1BO");
  std::filesystem::create_directories(src);
  for (const auto& f : std::filesystem::directory_iterator(std::string(data) + "/enc/US4SC1BO"))
    std::filesystem::copy_file(f.path(), src / f.path().filename());
  HostRef h;
  ASSERT_EQ(h->LoadSettings(dir.Path("user-settings.json")), "");
  Answers a;
  a.host = h.host;
  a.path = dir.Path("catalog.sqlite");
  a.directory = dir.Path("SC/ENC_ROOT");
  h->SetRequestHandler(&Answer, &a);
  ASSERT_EQ(h->Execute("map.sources"), "");

  ASSERT_EQ(h->Execute("map.options"), "");
  ASSERT_EQ(h->TakeOptionsRequest(), fv::desk::kOptionsMap);
  const int kind = fv::desk::kOptionsMap;
  const int page = PageWith(h.host, kind, "enc.charts_dir");
  ASSERT_GE(page, 0);
  ASSERT_EQ(h->OptionsActionCount(kind, page), 2);
  const fv::desk::HostOptionsAction folder = h->OptionsActionAt(kind, page, 1);
  EXPECT_EQ(folder.command, "enc.import_folder");
  EXPECT_EQ(folder.label, "Import Folder…");
  EXPECT_EQ(h->OptionsActionAt(kind, page, 2).command, "");
  ASSERT_EQ(h->SetOptionValue(kind, page, "enc.charts_dir", dir.Path("charts")), "");
  ASSERT_EQ(h->ApplyOptions(kind), "");

  ASSERT_TRUE(h->IsEnabled(folder.command));
  ASSERT_EQ(h->Execute(folder.command), "");
  EXPECT_TRUE(h->JobActive());
  for (int i = 0; i < 4000 && h->JobActive(); ++i) {
    h->Tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_FALSE(h->JobActive());
  const std::string notice = h->TakeNotice();
  EXPECT_EQ(notice.rfind("SC: 1 cell, 0 updates applied\n", 0), 0u) << notice;
  EXPECT_TRUE(std::filesystem::exists(dir.Path("charts/enc/SC/US4SC1BO/US4SC1BO.000")));
  h->SetRequestHandler(nullptr, nullptr);
}

TEST_F(DeskHostStub, TheOsmPageReloadButtonRunsThroughSetOptionValue) {
  Scratch dir;
  const std::string style = dir.Path("style.json");
  std::ofstream(style) << R"({"version":8,"name":"t","layers":[]})";
  HostRef h;
  ASSERT_EQ(h->LoadSettings(dir.Path("user-settings.json")), "");
  ASSERT_EQ(h->Execute("map.options"), "");
  ASSERT_EQ(h->TakeOptionsRequest(), fv::desk::kOptionsMap);
  const int kind = fv::desk::kOptionsMap;
  const int page = PageWith(h.host, kind, "osm.reload_style");
  ASSERT_GE(page, 0);
  ASSERT_EQ(h->SetOptionValue(kind, page, "osm.style", style), "");
  ASSERT_EQ(h->ApplyOptions(kind), "");
  EXPECT_EQ(std::string(h->OptionsFieldAt(kind, page, 0).key), "osm.style");
  const fv::desk::HostOptionsField reload = h->OptionsFieldAt(kind, page, 1);
  EXPECT_EQ(std::string(reload.key), "osm.reload_style");
  EXPECT_EQ(reload.type, fv::desk::kFieldAction);
  EXPECT_EQ(std::string(reload.label), "Reload");

  EXPECT_EQ(h->SetOptionValue(kind, page, "osm.reload_style", ""), "");
  EXPECT_FALSE(h->OptionsDirty(kind));
  std::ofstream(style) << "not json";
  const std::string error = h->SetOptionValue(kind, page, "osm.reload_style", "");
  EXPECT_NE(error.find("osm.style"), std::string::npos) << error;
  EXPECT_FALSE(h->OptionsDirty(kind));
  h->CloseOptions(kind);
  fv::desk::SetVectorMapConfig(fv::desk::VectorMapConfig());
}

TEST_F(DeskHostStub, ACatalogBuildReportsProgressThroughTick) {
  Scratch dir;
  const std::string root = dir.Path("data");
  std::filesystem::create_directories(root + "/rpf");
  HostRef h;
  h->Resize(400, 300, 1.0, 0.25);
  Answers a;
  a.host = h.host;
  a.directory = root;
  a.path = dir.Path("built.sqlite");
  h->SetRequestHandler(&Answer, &a);
  Tick(h.host);

  ASSERT_EQ(h->Execute("map.sources"), "");
  ASSERT_EQ(a.asked.size(), 1u);
  EXPECT_EQ(a.asked[0].kind, fv::desk::kRequestChooseSave);
  const HostTick asked = h->Tick();
  EXPECT_TRUE(asked.sources_requested);
  EXPECT_TRUE(h->TakeSourcesRequest());
  EXPECT_FALSE(h->TakeSourcesRequest());
  EXPECT_EQ(h->ScanRootCount(), 0);
  ASSERT_EQ(h->AddScanRoot(root), "");
  ASSERT_EQ(h->ScanRootCount(), 1);
  EXPECT_EQ(h->ScanRootAt(0), root);
  EXPECT_TRUE(h->ScanRootReachable(0));
  EXPECT_NE(h->AddScanRoot(root), "");

  ASSERT_EQ(h->GenerateCoverage(), "");
  EXPECT_TRUE(h->JobActive());
  EXPECT_FALSE(h->IsEnabled("map.generate_coverage"));

  bool job_changed = false, catalog_changed = asked.catalog_changed, menus_changed = false;
  for (int i = 0; i < 2000 && h->JobActive(); ++i) {
    const HostTick t = h->Tick();
    job_changed |= t.job_changed;
    catalog_changed |= t.catalog_changed;
    menus_changed |= t.menus_changed;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_FALSE(h->JobActive());
  EXPECT_TRUE(job_changed);
  EXPECT_TRUE(catalog_changed);
  EXPECT_TRUE(menus_changed);  // the Raster group appeared
  EXPECT_EQ(h->CatalogPath(), a.path);
  EXPECT_EQ(h->TakeNotice(), "Catalogued 3 frames from 1 source.");
  EXPECT_EQ(h->TakeNotice(), "");
  EXPECT_EQ(h->StatusProduct().rfind("cadrg ", 0), 0u) << h->StatusProduct();
  h->SetRequestHandler(nullptr, nullptr);
}

// A format upgrade drops the coverage and keeps the sources; so does this.
TEST_F(DeskHostStub, ACatalogWithoutItsCoverageIsRescannedWhenOpened) {
  Scratch dir;
  EmptyIni ini(dir);
  const std::string root = dir.Path("data");
  std::filesystem::create_directories(root + "/rpf");
  const std::string path = dir.Path("old.sqlite");
  {
    fv::Catalog cat;
    int64_t id = 0;
    ASSERT_TRUE(cat.Open(path).ok());
    ASSERT_TRUE(cat.AddDataSource(root + "/rpf", "cadrg", 0, &id).ok());
  }
  const auto finish = [](HostRef& h) {
    for (int i = 0; i < 2000 && h->JobActive(); ++i) {
      h->Tick();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  };
  {
    HostRef h;
    h->Resize(400, 300, 1.0, 0.25);
    ASSERT_EQ(h->OpenCatalog(path), "");
    EXPECT_TRUE(h->JobActive());
    // The camera a launch restores is not lost to the finished scan.
    h->GoTo(32.5, -80.5, 5e5);
    finish(h);
    ASSERT_FALSE(h->JobActive());
    EXPECT_EQ(h->TakeNotice(), "Catalogued 3 frames from 1 source.");
    EXPECT_NEAR(h->CenterLat(), 32.5, 1e-9);
    EXPECT_NEAR(h->CenterLon(), -80.5, 1e-9);
  }
  {
    // Its coverage is back: nothing to do on the next launch.
    HostRef h;
    ASSERT_EQ(h->OpenCatalog(path), "");
    EXPECT_FALSE(h->JobActive());
  }
  {
    fv::Catalog cat;
    std::vector<fv::DataSourceRow> rows;
    int64_t id = 0;
    ASSERT_TRUE(cat.Open(path).ok());
    ASSERT_TRUE(cat.DataSources(&rows).ok());
    for (const auto& r : rows) ASSERT_TRUE(cat.RemoveDataSource(r.id).ok());
    ASSERT_TRUE(cat.AddDataSource(root + "/rpf", "cadrg", 0, &id).ok());
  }
  // An unmounted volume keeps its place in the list and is named.
  std::filesystem::remove_all(root);
  HostRef h;
  ASSERT_EQ(h->OpenCatalog(path), "");
  EXPECT_FALSE(h->JobActive());
  EXPECT_NE(h->TakeNotice().find("cannot reach " + root), std::string::npos);
  EXPECT_EQ(h->ScanRootCount(), 1);
}

// MARK: Overlay drawing

/// Four drawable series over the same degree square at 1:4M, 1:2M, 1:1M and
/// 1:500k, S0 to S3, each tiled in quarter-degree frames.
class DeskHostDrawn : public DeskHostStub {
 protected:
  void SetUp() override {
    fv::ClearFormatRegistryForTest();
    StubRasterReads().Reset();
    std::vector<fv::FrameInfo> frames;
    const double scales[] = {4e6, 2e6, 1e6, 5e5};
    for (int k = 0; k < 4; ++k) {
      const std::string key = "S" + std::to_string(k);
      for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
          const std::string name = key + "_" + std::to_string(i) + std::to_string(j);
          const GeoRect r{{32 + 0.25 * i, -81 + 0.25 * j}, {32.25 + 0.25 * i, -80.75 + 0.25 * j}};
          frames.push_back(Frame(name.c_str(), r, key.c_str(), scales[k]));
        }
    }
    StubFrames()["cadrg"] = frames;
    ASSERT_TRUE(fv::desk::test::RegisterDrawableStubFormat("cadrg").ok());
  }
  void TearDown() override {
    StubRasterReads().Release();
    DeskHostStub::TearDown();
  }

  std::vector<uint8_t> Pixels(DeskHost* h) {
    const uint8_t* px = h->FramePixels();
    return std::vector<uint8_t>(px, px + static_cast<size_t>(h->FrameWidth()) * h->FrameHeight() * 4);
  }
};

TEST_F(DeskHostDrawn, AnUnreadableFrameIsSkippedAndNamedInTheStatusBar) {
  Scratch dir;
  const std::string path = MakeCatalog(dir);
  // S3_11 is in view at 32.5, -80.5 but its file no longer opens.
  auto& frames = StubFrames()["cadrg"];
  frames.erase(std::remove_if(frames.begin(), frames.end(),
                              [](const fv::FrameInfo& f) { return f.path == "S3_11"; }),
               frames.end());
  HostRef h;
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 5e5);
  ASSERT_TRUE(Settle(h.host).new_frame);
  // The frames that do open still draw.
  const std::vector<uint8_t> px = Pixels(h.host);
  EXPECT_EQ(px[(150u * 400u + 300u) * 4u + 2], 200);
  const std::string message = h->StatusMessage();
  EXPECT_EQ(message.rfind("1 map file could not be read: ", 0), 0u) << message;
  EXPECT_NE(message.find("S3_11"), std::string::npos) << message;
}

TEST_F(DeskHostDrawn, TheRenderWorkerAndCatalogBuildLogToTheFile) {
  Scratch dir;
  EmptyIni ini(dir);
  HostRef h;
  EXPECT_EQ(h->LogFilePath(), "");
  ASSERT_EQ(h->LoadSettings(dir.Path("user.ini")), "");
  ASSERT_EQ(h->StartLog(dir.Path("logs"), "9.9-test"), "");
  const std::string log = h->LogFilePath();
  EXPECT_EQ(log.rfind(dir.Path("logs") + "/Peregrine-", 0), 0u) << log;

  // The catalog build thread: one source that scans, one format nobody knows.
  const std::string path = dir.Path("catalog.sqlite");
  {
    fv::desk::CatalogBuild build(path, {{"cadrg", {"/stub/cadrg"}}, {"nosuch", {"/stub/x"}}},
                                 false);
    build.Wait();
  }
  // The render worker: S3_11 is in view at 32.5, -80.5 but no longer opens.
  auto& frames = StubFrames()["cadrg"];
  frames.erase(std::remove_if(frames.begin(), frames.end(),
                              [](const fv::FrameInfo& f) { return f.path == "S3_11"; }),
               frames.end());
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 5e5);
  ASSERT_TRUE(Settle(h.host).new_frame);
  Settle(h.host);  // a second frame over the same file does not log it again

  std::vector<std::string> lines;
  std::ifstream in(log);
  for (std::string line; std::getline(in, line);) lines.push_back(line);
  ASSERT_FALSE(lines.empty());
  EXPECT_NE(lines[0].find("Peregrine 9.9-test started on "), std::string::npos) << lines[0];
  EXPECT_NE(lines[0].find("user settings " + dir.Path("user.ini")), std::string::npos);
  auto count = [&lines](const std::string& a, const std::string& b) {
    return std::count_if(lines.begin(), lines.end(), [&](const std::string& l) {
      return l.find(a) != std::string::npos && l.find(b) != std::string::npos;
    });
  };
  EXPECT_EQ(count(" I catalog fv_desk_catalog_build.cpp:", "cadrg /stub/cadrg: 64 frames"), 1);
  EXPECT_EQ(count(" W catalog fv_desk_catalog_build.cpp:", "nosuch /stub/x"), 1);
  EXPECT_EQ(count(" W render fv_desk_host.cpp:", "render: skipped S3_11"), 1);
  EXPECT_EQ(count(" I ", "catalog opened: " + path), 1);
}

TEST_F(DeskHostDrawn, AGridToggledFromTheMenuDrawsOverTheSameBaseMap) {
  Scratch dir;
  const std::string path = MakeCatalog(dir);
  HostRef h;
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 5e5);
  ASSERT_TRUE(Settle(h.host).new_frame);
  const int reads = StubRasterReads().Count();
  ASSERT_GT(reads, 0);
  const std::vector<uint8_t> plain = Pixels(h.host);
  // The stub colour at the centre: the base map drew.
  const size_t mid = (150u * 400u + 200u) * 4u;
  EXPECT_EQ(plain[mid + 2], 200);

  ASSERT_EQ(h->Execute("overlay.toggle.fv.grid"), "");
  EXPECT_TRUE(h->IsChecked("overlay.toggle.fv.grid"));
  EXPECT_TRUE(Settle(h.host).new_frame);
  EXPECT_NE(Pixels(h.host), plain);
  EXPECT_EQ(StubRasterReads().Count(), reads);

  ASSERT_EQ(h->Execute("overlay.toggle.fv.grid"), "");
  EXPECT_TRUE(Settle(h.host).new_frame);
  EXPECT_EQ(Pixels(h.host), plain);
  EXPECT_EQ(StubRasterReads().Count(), reads);
}

/// Strong red pixels: grid ink after its line colour is set to red.
int RedCount(const std::vector<uint8_t>& px) {
  int n = 0;
  for (size_t i = 0; i + 3 < px.size(); i += 4) n += px[i] > 200 && px[i + 1] < 60 && px[i + 2] < 60;
  return n;
}

// DK6's proof: the Grid page changes colour and ticks through the generic
// field API, with no Grid-specific code in the host or the test.
TEST_F(DeskHostDrawn, TheGridOptionsPageChangesColourAndTicks) {
  Scratch dir;
  EmptyIni ini(dir);
  const std::string path = MakeCatalog(dir);
  HostRef h;
  ASSERT_EQ(h->LoadSettings(dir.Path("user-settings.json")), "");
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 5e5);
  ASSERT_EQ(h->Execute("overlay.toggle.fv.grid"), "");
  ASSERT_TRUE(Settle(h.host).new_frame);
  const std::vector<uint8_t> before = Pixels(h.host);
  ASSERT_EQ(RedCount(before), 0);
  const int reads = StubRasterReads().Count();

  ASSERT_EQ(h->Execute("overlay.options"), "");
  EXPECT_TRUE(h->Tick().options_requested);
  ASSERT_EQ(h->TakeOptionsRequest(), fv::desk::kOptionsOverlay);
  EXPECT_EQ(h->TakeOptionsRequest(), -1);
  const int kind = fv::desk::kOptionsOverlay;
  const int page = PageWith(h.host, kind, "line_color");
  ASSERT_GE(page, 0);

  ASSERT_EQ(h->SetOptionValue(kind, page, "line_color", "#FF0000FF"), "");
  ASSERT_EQ(h->SetOptionValue(kind, page, "show_casing", "false"), "");
  EXPECT_TRUE(h->OptionsDirty(kind));
  ASSERT_EQ(h->ApplyOptions(kind), "");
  EXPECT_FALSE(h->OptionsDirty(kind));
  ASSERT_TRUE(Settle(h.host).new_frame);
  const std::vector<uint8_t> red = Pixels(h.host);
  EXPECT_GT(RedCount(red), 0);

  ASSERT_EQ(h->SetOptionValue(kind, page, "show_ticks", "false"), "");
  ASSERT_EQ(h->ApplyOptions(kind), "");
  ASSERT_TRUE(Settle(h.host).new_frame);
  const std::vector<uint8_t> no_ticks = Pixels(h.host);
  EXPECT_NE(no_ticks, red);
  EXPECT_LT(RedCount(no_ticks), RedCount(red));
  // Overlay options never redraw the base map.
  EXPECT_EQ(StubRasterReads().Count(), reads);

  fv::desk::UserSettings saved;
  ASSERT_TRUE(saved.Load(dir.Path("user-settings.json")).ok());
  EXPECT_EQ(saved.Get("grid.line_color"), "#FF0000FF");
  EXPECT_EQ(saved.Get("grid.show_ticks"), "false");
  h->CloseOptions(kind);
  EXPECT_FALSE(h->OptionsOpen(kind));
}

TEST_F(DeskHostDrawn, AMapOptionChangeRedrawsTheBaseMap) {
  Scratch dir;
  EmptyIni ini(dir);
  const std::string path = MakeCatalog(dir);
  HostRef h;
  ASSERT_EQ(h->LoadSettings(dir.Path("user-settings.json")), "");
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 5e5);
  ASSERT_TRUE(Settle(h.host).new_frame);
  const int reads = StubRasterReads().Count();

  ASSERT_EQ(h->Execute("map.options"), "");
  ASSERT_EQ(h->TakeOptionsRequest(), fv::desk::kOptionsMap);
  const int kind = fv::desk::kOptionsMap;
  ASSERT_EQ(h->OptionsPageCount(kind), 6);
  EXPECT_EQ(std::string(h->OptionsPageTitle(kind, 0)), "Elevation");
  ASSERT_EQ(h->SetOptionValue(kind, 0, "elevation_bands_ft", "5000, 2500"), "");
  EXPECT_EQ(std::string(h->OptionsFieldAt(kind, 0, 0).value), "2500,5000");
  ASSERT_EQ(h->ApplyOptions(kind), "");
  EXPECT_EQ(fv::DtedShadedElevationBands(), (std::vector<int>{2500, 5000}));
  ASSERT_TRUE(Settle(h.host).new_frame);
  EXPECT_GT(StubRasterReads().Count(), reads);

  // A new host reads the saved breaks back.
  fv::SetDtedShadedElevationBands({});
  HostRef next;
  ASSERT_EQ(next->LoadSettings(dir.Path("user-settings.json")), "");
  EXPECT_EQ(fv::DtedShadedElevationBands(), (std::vector<int>{2500, 5000}));
  fv::SetDtedShadedElevationBands({});
}

TEST_F(DeskHostStub, ShellStateSurvivesARelaunchInTheUserSettingsFile) {
  Scratch dir;
  EmptyIni ini(dir);
  const std::string path = MakeCatalog(dir);
  {
    HostRef h;
    ASSERT_EQ(h->LoadSettings(dir.Path("user-settings.json")), "");
    EXPECT_EQ(h->LastCatalog(), "");
    EXPECT_FALSE(h->RestoreView());
    EXPECT_TRUE(h->ShellFlag("find.map_view_only", true));
    h->Resize(400, 300, 1.0, 0.25);
    ASSERT_EQ(h->OpenCatalog(path), "");
    h->GoTo(32.5, -80.5, 5e5);
    h->RememberView();
    h->SetShellFlag("layers_panel.shown", true);
    h->SetShellFlag("find.map_view_only", false);
    EXPECT_EQ(h->SaveUserSettings(), "");
  }
  HostRef next;
  ASSERT_EQ(next->LoadSettings(dir.Path("user-settings.json")), "");
  EXPECT_EQ(next->LastCatalog(), path);
  EXPECT_TRUE(next->ShellFlag("layers_panel.shown", false));
  EXPECT_FALSE(next->ShellFlag("find.map_view_only", true));
  next->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(next->OpenCatalog(path), "");
  ASSERT_TRUE(next->RestoreView());
  EXPECT_NEAR(next->CenterLat(), 32.5, 1e-6);
  EXPECT_NEAR(next->CenterLon(), -80.5, 1e-6);
  EXPECT_NEAR(next->ScaleDenom(), 5e5, 1.0);
}

TEST_F(DeskHostStub, ALaunchOpensTheLastCatalogElseTheDefaultOne) {
  Scratch dir;
  EmptyIni ini(dir);
  const std::string settings = dir.Path("user-settings.json");
  const std::string fallback = dir.Path("data/catalog.sqlite");
  const std::string mine = MakeCatalog(dir);
  {
    HostRef h;
    ASSERT_EQ(h->LoadSettings(settings), "");
    h->Resize(400, 300, 1.0, 0.25);
    EXPECT_EQ(h->OpenStartupCatalog(fallback), "");
    EXPECT_EQ(h->CatalogPath(), fallback);  // made on the first launch
    ASSERT_EQ(h->OpenCatalog(mine), "");
    h->GoTo(32.5, -80.5, 5e5);
    h->RememberView();
    EXPECT_EQ(h->SaveUserSettings(), "");
  }
  {
    HostRef h;
    ASSERT_EQ(h->LoadSettings(settings), "");
    h->Resize(400, 300, 1.0, 0.25);
    EXPECT_EQ(h->OpenStartupCatalog(fallback), "");
    EXPECT_EQ(h->CatalogPath(), mine);
    EXPECT_NEAR(h->CenterLat(), 32.5, 1e-6);
    EXPECT_NEAR(h->ScaleDenom(), 5e5, 1.0);
  }
  std::filesystem::remove(mine);
  HostRef h;
  ASSERT_EQ(h->LoadSettings(settings), "");
  EXPECT_NE(h->OpenStartupCatalog(fallback).find(mine), std::string::npos);
  EXPECT_EQ(h->CatalogPath(), fallback);
  EXPECT_EQ(h->LastCatalog(), fallback);  // reported once
}

TEST(DeskHost, AnUnreadableUserSettingsFileIsNeverOverwritten) {
  Scratch dir;
  EmptyIni ini(dir);
  const std::string path = dir.Path("user-settings.json");
  {
    std::FILE* f = std::fopen(path.c_str(), "w");
    ASSERT_NE(f, nullptr);
    std::fputs("{ \"values\": { \"grid.line_width\": \"2\", } ", f);
    std::fclose(f);
  }
  HostRef h;
  EXPECT_NE(h->LoadSettings(path), "");
  ASSERT_EQ(h->Execute("overlay.options"), "");
  const int kind = fv::desk::kOptionsOverlay;
  const int page = PageWith(h.host, kind, "line_width");
  ASSERT_GE(page, 0);
  ASSERT_EQ(h->SetOptionValue(kind, page, "line_width", "4"), "");
  ASSERT_EQ(h->ApplyOptions(kind), "");
  std::FILE* f = std::fopen(path.c_str(), "r");
  ASSERT_NE(f, nullptr);
  char buf[128] = {};
  std::fread(buf, 1, sizeof buf - 1, f);
  std::fclose(f);
  EXPECT_NE(std::string(buf).find("\"2\", }"), std::string::npos);
}

TEST(DeskHost, OptionsFieldsDescribeTheirControls) {
  HostRef h;
  ASSERT_EQ(h->Execute("overlay.options"), "");
  const int kind = fv::desk::kOptionsOverlay;
  const int page = PageWith(h.host, kind, "line_width");
  ASSERT_GE(page, 0);
  bool saw_width = false;
  std::string previous_section;
  for (int f = 0; f < h->OptionsFieldCount(kind, page); ++f) {
    const fv::desk::HostOptionsField field = h->OptionsFieldAt(kind, page, f);
    if (std::string(field.key) == "line_width") {
      saw_width = true;
      EXPECT_EQ(field.type, fv::desk::kFieldInt);
      EXPECT_EQ(std::string(field.section), "Lines");
      EXPECT_EQ(field.min, 1);
      EXPECT_EQ(field.max, 8);
    }
    if (std::string(field.key) == "line_color") EXPECT_EQ(field.type, fv::desk::kFieldColor);
  }
  EXPECT_TRUE(saw_width);
  EXPECT_NE(h->SetOptionValue(kind, page, "line_width", "wide"), "");
  EXPECT_NE(h->SetOptionValue(kind, page, "no_such_key", "1"), "");
  EXPECT_NE(h->SetOptionValue(kind, 99, "line_width", "2"), "");
  ASSERT_EQ(h->SetOptionValue(kind, page, "line_width", "3"), "");
  EXPECT_TRUE(h->OptionsDirty(kind));
  h->RevertOptions(kind);
  EXPECT_FALSE(h->OptionsDirty(kind));
  ASSERT_EQ(h->SetOptionValue(kind, page, "line_width", "3"), "");
  ASSERT_EQ(h->ResetOptionsPage(kind, page), "");
  EXPECT_FALSE(h->OptionsDirty(kind));
  EXPECT_FALSE(h->OptionsOpen(fv::desk::kOptionsMap));
  EXPECT_EQ(h->OptionsPageCount(fv::desk::kOptionsMap), 0);
}

TEST_F(DeskHostDrawn, AHeldPageUpRendersOnlyTheLastStep) {
  Scratch dir;
  const std::string path = MakeCatalog(dir);
  HostRef h;
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 4e6);
  ASSERT_EQ(h->StatusProduct(), "cadrg S0");
  ASSERT_TRUE(Settle(h.host).new_frame);
  const uint64_t frames = h->FramesRendered();
  // S0 and S1 both show all sixteen of their frames; S3 shows fewer.
  const int whole_series = StubRasterReads().Count();

  // The first step's render is held inside its first map frame while the
  // key repeats twice more.
  const int before = StubRasterReads().Count();
  StubRasterReads().Hold();
  h->Step(+1);
  Tick(h.host);
  StubRasterReads().WaitUntilHeld();
  h->Step(+1);
  Tick(h.host);
  h->Step(+1);
  Tick(h.host);
  ASSERT_EQ(h->StatusProduct(), "cadrg S3");
  StubRasterReads().Release();

  EXPECT_TRUE(Settle(h.host).new_frame);
  // The held render was abandoned after its first map frame and the middle
  // step never started.
  EXPECT_EQ(h->FramesRendered(), frames + 1);
  EXPECT_LT(StubRasterReads().Count() - before, whole_series);
  const FramePlacement p = h->Placement();
  ASSERT_TRUE(p.valid);
  EXPECT_NEAR(p.a, 1.0, 1e-9);
  EXPECT_NEAR(p.tx, 0.0, 1e-6);
}

TEST_F(DeskHostDrawn, AnOverlayChangeNeitherWaitsForNorRedrawsTheBaseMap) {
  Scratch dir;
  const std::string path = MakeCatalog(dir);
  HostRef h;
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 5e5);
  ASSERT_TRUE(Settle(h.host).new_frame);
  const int one_base = StubRasterReads().Count();
  const std::vector<uint8_t> plain = Pixels(h.host);
  h->GoTo(32.6, -80.6, 5e5);
  ASSERT_TRUE(Settle(h.host).new_frame);
  const uint64_t frames = h->FramesRendered();

  // Back to the first view, its base map held mid-render.
  const int before = StubRasterReads().Count();
  StubRasterReads().Hold();
  h->GoTo(32.5, -80.5, 5e5);
  Tick(h.host);
  StubRasterReads().WaitUntilHeld();
  // The command takes the stack lock, which the base map pass does not hold.
  auto toggled = std::async(std::launch::async,
                            [&h] { return h->Execute("overlay.toggle.fv.grid"); });
  const bool returned =
      toggled.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
  StubRasterReads().Release();
  EXPECT_TRUE(returned);
  EXPECT_EQ(toggled.get(), "");

  EXPECT_TRUE(Settle(h.host).new_frame);
  // One frame, with the grid, over one rendering of the base map.
  EXPECT_EQ(h->FramesRendered(), frames + 1);
  EXPECT_EQ(StubRasterReads().Count() - before, one_base);
  EXPECT_NE(Pixels(h.host), plain);
}

TEST(DeskHostData, DrawsAGeoTiffBaseMap) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  const std::string dir = root ? std::string(root) + "/geotiff" : std::string();
  if (dir.empty() || !std::filesystem::exists(dir)) GTEST_SKIP() << "no testdata/geotiff";
  fv::ClearFormatRegistryForTest();
  fv::RegisterBuiltinFormats();
  Scratch scratch;
  const std::string path = scratch.Path("catalog.sqlite");
  {
    fv::Catalog cat;
    ASSERT_TRUE(cat.Open(path).ok());
    int64_t src = 0;
    int added = 0;
    ASSERT_TRUE(cat.AddDataSource(dir, "geotiff", 0, &src).ok());
    ASSERT_TRUE(cat.Scan(src, &added).ok());
    ASSERT_GT(added, 0);
  }
  HostRef h;
  h->Resize(128, 128, 2.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  EXPECT_EQ(h->StatusProduct().rfind("geotiff ", 0), 0u) << h->StatusProduct();
  ASSERT_TRUE(Settle(h.host).new_frame);
  ASSERT_EQ(h->FrameWidth(), 256);
  const uint8_t* px = h->FramePixels();
  int lit = 0;
  for (int i = 0; i < 256 * 256; ++i) lit += (px[4 * i] | px[4 * i + 1] | px[4 * i + 2]) != 0;
  EXPECT_GT(lit, 256 * 256 / 4);
  fv::ClearFormatRegistryForTest();
}

TEST(DeskHostData, GenerateCoverageFindsEncAndOsm) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  const std::string enc = root ? std::string(root) + "/enc" : std::string();
  const std::string osm = root ? std::string(root) + "/OSM/kiawah.mbtiles" : std::string();
  if (enc.empty() || !std::filesystem::exists(enc) || !std::filesystem::exists(osm))
    GTEST_SKIP() << "no testdata/enc or testdata/OSM/kiawah.mbtiles";
  fv::ClearFormatRegistryForTest();
  Scratch dir;
  // A scan root of just the two trees; the full OSM directory holds a large pyramid.
  const std::string data = dir.Path("data");
  std::filesystem::create_directories(data + "/OSM");
  std::filesystem::create_directory_symlink(enc, data + "/enc");
  std::filesystem::create_symlink(osm, data + "/OSM/kiawah.mbtiles");

  HostRef h;  // registers the formats
  h->Resize(400, 300, 1.0, 0.25);
  Answers a;
  a.host = h.host;
  a.path = dir.Path("built.sqlite");
  h->SetRequestHandler(&Answer, &a);
  ASSERT_EQ(h->Execute("map.sources"), "");
  ASSERT_EQ(h->AddScanRoot(data), "");
  ASSERT_EQ(h->GenerateCoverage(), "");
  for (int i = 0; i < 6000 && h->JobActive(); ++i) {
    h->Tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_FALSE(h->JobActive());
  EXPECT_EQ(h->TakeError(), "");
  EXPECT_EQ(h->TakeNotice(), "Catalogued 9 frames from 2 sources.");
  EXPECT_TRUE(h->IsEnabled("map.group.enc"));
  EXPECT_TRUE(h->IsEnabled("map.group.osm"));

  // Charleston harbour, then Kiawah Island.
  ASSERT_EQ(h->Execute("map.group.enc"), "");
  h->GoTo(32.78, -79.93, 20e3);
  EXPECT_EQ(h->StatusProduct().rfind("enc ", 0), 0u) << h->StatusProduct();
  ASSERT_EQ(h->Execute("map.group.osm"), "");
  h->GoTo(32.61, -80.08, 50e3);
  EXPECT_EQ(h->StatusProduct(), "osm kiawah");
  h->SetRequestHandler(nullptr, nullptr);
  fv::ClearFormatRegistryForTest();
}

TEST(DeskHostData, DrawsShadedReliefFromDted) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  const std::string dir = root ? std::string(root) + "/dted" : std::string();
  if (dir.empty() || !std::filesystem::exists(dir)) GTEST_SKIP() << "no testdata/dted";
  // The published sample set carries DTED1 only.
  if (!std::filesystem::exists(dir + "/w081/n32.dt2")) GTEST_SKIP() << "no DTED2 cell w081/n32";
  fv::ClearFormatRegistryForTest();
  fv::RegisterBuiltinFormats();
  Scratch scratch;
  const std::string path = scratch.Path("catalog.sqlite");
  {
    fv::Catalog cat;
    ASSERT_TRUE(cat.Open(path).ok());
    // Generate Coverage scans the cell tree twice, as elevation and as relief.
    for (const char* format : {"dted", "dted-shaded"}) {
      int64_t src = 0;
      int added = 0;
      ASSERT_TRUE(cat.AddDataSource(dir, format, 0, &src).ok());
      ASSERT_TRUE(cat.Scan(src, &added).ok());
      ASSERT_GT(added, 0);
    }
  }
  HostRef h;
  h->Resize(128, 128, 2.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  // Inland of Charleston, in the one cell with both DTED1 and DTED2.
  h->GoTo(32.5, -80.5, 500e3);
  EXPECT_EQ(h->StatusProduct(), "dted-shaded DTED1");
  ASSERT_EQ(h->Execute("map.zoom_in"), "");
  EXPECT_EQ(h->StatusProduct(), "dted-shaded DTED2");
  ASSERT_TRUE(Settle(h.host).new_frame);
  ASSERT_EQ(h->FrameWidth(), 256);
  const uint8_t* px = h->FramePixels();
  int lit = 0;
  for (int i = 0; i < 256 * 256; ++i) lit += (px[4 * i] | px[4 * i + 1] | px[4 * i + 2]) != 0;
  EXPECT_GT(lit, 256 * 256 / 4);
  fv::ClearFormatRegistryForTest();
}

TEST(DeskHostData, StatusShowsTheTerrainHeightUnderTheCursorInFeet) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  const std::string dir = root ? std::string(root) + "/dted" : std::string();
  if (dir.empty() || !std::filesystem::exists(dir)) GTEST_SKIP() << "no testdata/dted";
  fv::ClearFormatRegistryForTest();
  fv::RegisterBuiltinFormats();
  Scratch scratch;
  const std::string path = scratch.Path("catalog.sqlite");
  {
    fv::Catalog cat;
    ASSERT_TRUE(cat.Open(path).ok());
    int64_t src = 0;
    int added = 0;
    ASSERT_TRUE(cat.AddDataSource(dir, "dted", 0, &src).ok());
    ASSERT_TRUE(cat.Scan(src, &added).ok());
  }
  HostRef h;
  h->Resize(128, 128, 2.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 500e3);
  EXPECT_EQ(h->StatusElevation(), "");  // no cursor
  h->Hover(64, 64);
  fv::DtedElevationSource dted(dir);
  float meters = 0;
  ASSERT_TRUE(dted.GetElevation(fv::GeoPoint{h->CenterLat(), h->CenterLon()}, &meters).ok());
  const std::string text = h->StatusElevation();
  ASSERT_GE(text.size(), 4u);
  EXPECT_EQ(text.substr(text.size() - 3), " ft");
  EXPECT_NEAR(std::stod(text), meters / 0.3048, 0.5) << text;
  h->HoverExit();
  EXPECT_EQ(h->StatusElevation(), "");
  fv::ClearFormatRegistryForTest();
}

TEST(DeskHostData, TheRouteProfileChartsTheCatalogsDted) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  const std::string dir = root ? std::string(root) + "/dted" : std::string();
  if (dir.empty() || !std::filesystem::exists(dir)) GTEST_SKIP() << "no testdata/dted";
  fv::ClearFormatRegistryForTest();
  fv::RegisterBuiltinFormats();
  Scratch scratch;
  const std::string path = scratch.Path("catalog.sqlite");
  {
    fv::Catalog cat;
    ASSERT_TRUE(cat.Open(path).ok());
    int64_t src = 0;
    int added = 0;
    ASSERT_TRUE(cat.AddDataSource(dir, "dted", 0, &src).ok());
    ASSERT_TRUE(cat.Scan(src, &added).ok());
  }
  HostRef h;
  h->Resize(256, 256, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 500e3);
  ASSERT_EQ(h->Execute(std::string("editor.mode.") + fv::RouteOverlay::kTypeId), "");
  h->Tick();
  h->WaitForRender();
  h->Tick();  // the route now has a projection to place clicks with
  ASSERT_TRUE(h->KeyDown('A', 'a', false, false, false, false));
  h->PointerDown(60, 60);
  h->PointerUp(60, 60);
  h->PointerDown(200, 180);
  h->PointerUp(200, 180);

  std::string tool;
  for (int i = 0; i < h->ToolbarEntryCount(); ++i)
    if (h->ToolbarEntryAt(i).icon == "elevation_profile") tool = h->ToolbarEntryAt(i).id;
  ASSERT_FALSE(tool.empty());
  ASSERT_TRUE(h->IsEnabled(tool));
  ASSERT_EQ(h->Execute(tool), "");
  EXPECT_TRUE(h->Tick().profile_requested);
  EXPECT_TRUE(h->TakeRouteProfileRequest());
  EXPECT_FALSE(h->TakeRouteProfileRequest());
  ASSERT_TRUE(h->RouteProfileOpen());

  h->LayoutRouteProfile(720, 340);
  ASSERT_TRUE(h->RouteProfileBox().valid) << h->RouteProfileMessage();
  ASSERT_GT(h->RouteProfileRunCount(), 0);
  EXPECT_GT(h->RouteProfileRunLength(0), 100);
  EXPECT_EQ(h->RouteProfileTickCount(0), 6);
  EXPECT_NE(h->RouteProfileTickLabel(1, 0).find(" ft"), std::string::npos);
  EXPECT_NE(h->RouteProfileStats().find("200 samples"), std::string::npos)
      << h->RouteProfileStats();

  // The readout at the start is the DTED height at the first waypoint.
  const std::string first = h->RouteProfileReadout(h->RouteProfileBox().x0);
  const size_t ft = first.find(" ft   ");
  ASSERT_NE(ft, std::string::npos) << first;
  const size_t elev_at = first.rfind("   ", ft - 1) + 3;
  double lat = 0, lon = 0;
  ASSERT_EQ(std::sscanf(first.c_str() + ft + 6, "%lf, %lf", &lat, &lon), 2) << first;
  fv::DtedElevationSource dted(dir);
  float meters = 0;
  ASSERT_TRUE(dted.GetElevation(fv::GeoPoint{lat, lon}, &meters).ok());
  std::string feet = first.substr(elev_at, ft - elev_at);
  feet.erase(std::remove(feet.begin(), feet.end(), ','), feet.end());
  EXPECT_NEAR(std::stod(feet), meters / 0.3048, 0.5) << first;

  h->CloseRouteProfile();
  EXPECT_FALSE(h->RouteProfileOpen());
  fv::ClearFormatRegistryForTest();
}

}  // namespace

TEST(DeskHost, LayersPanelReadsAndChangesTheStack) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  EXPECT_EQ(h->Execute("overlay.layers"), "");
  EXPECT_TRUE(h->Tick().layers_requested);
  EXPECT_TRUE(h->TakeLayersRequest());
  EXPECT_FALSE(h->TakeLayersRequest());
  EXPECT_EQ(h->LayerCount(), 0);

  EXPECT_EQ(h->Execute(std::string("overlay.toggle.") + fv::app::kGridTypeId), "");
  EXPECT_TRUE(h->Tick().layers_changed);
  ASSERT_EQ(h->LayerCount(), 1);
  EXPECT_EQ(h->LayerTypeName(0), "Lat/Lon Grid");
  EXPECT_EQ(h->LayerIcon(0), "grid");
  EXPECT_TRUE(h->LayerVisible(0));
  EXPECT_FALSE(h->LayerHasOpacity(0));

  EXPECT_EQ(h->SetLayerVisible(0, false), "");
  EXPECT_FALSE(h->LayerVisible(0));
  EXPECT_TRUE(h->Tick().redraw);
  EXPECT_NE(h->SetLayerOpacity(0, 50), "");  // the grid has no opacity
  EXPECT_NE(h->SetLayerVisible(3, true), "");
  EXPECT_EQ(h->LayerName(3), "");
  h->WaitForRender();
}

TEST(DeskHost, SourcesViewMenusAndPropertiesFlattenForAShell) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  fv::desk::test::Scratch scratch;
  const std::string rivers = scratch.Path("rivers.geojson");
  std::filesystem::copy_file(FV_FEATURE_RIVERS, rivers);
  EXPECT_EQ(h->Execute(std::string("overlay.toggle.") + fv::app::kGridTypeId), "");
  ASSERT_EQ(h->OpenOverlayFile(rivers), "");
  EXPECT_TRUE(h->Tick().layers_changed);
  ASSERT_EQ(h->SourceCount(), 2);
  EXPECT_EQ(h->SourceName(0), "rivers.geojson");
  EXPECT_EQ(h->SourcePath(0), rivers);
  EXPECT_EQ(h->SourceName(1), "Lat/Lon Grid");
  EXPECT_EQ(h->SourceShown(0), 2);
  EXPECT_TRUE(h->SourceCurrent(0));
  ASSERT_EQ(h->SourceLayerCount(0), 1);
  EXPECT_EQ(h->LayerName(h->SourceLayerRow(0, 0)), "Charleston rivers");
  EXPECT_EQ(h->SourceLayerRow(0, 1), -1);

  EXPECT_EQ(h->SetSourceVisible(0, false), "");
  EXPECT_EQ(h->SourceShown(0), 0);
  EXPECT_EQ(h->MoveSource(0, 1), "");
  EXPECT_EQ(h->SourceName(0), "Lat/Lon Grid");
  EXPECT_NE(h->MoveSource(0, 5), "");

  ASSERT_GT(h->LayerMenuEntryCount(), 0);
  EXPECT_EQ(h->LayerMenuEntryAt(0).id, "layers.properties");
  EXPECT_EQ(h->LayerMenuEntryAt(0).kind, fv::desk::kMenuCommand);
  EXPECT_EQ(h->SourceMenuEntryAt(0).id, "layers.source.properties");
  EXPECT_EQ(h->SourceMenuEntryAt(99).kind, fv::desk::kMenuSeparator);

  EXPECT_EQ(h->SelectSource(1), "");
  EXPECT_EQ(h->Execute("layers.properties"), "");
  EXPECT_TRUE(h->Tick().properties_requested);
  EXPECT_TRUE(h->TakeLayerPropertiesRequest());
  EXPECT_FALSE(h->TakeLayerPropertiesRequest());
  EXPECT_EQ(h->LayerPropertiesTitle(), "Layer Properties — Charleston rivers");
  ASSERT_GT(h->LayerPropertyCount(), 3);
  EXPECT_EQ(h->LayerPropertySection(0), "Layer");
  EXPECT_EQ(h->LayerPropertyKey(0), "Name");
  EXPECT_EQ(h->LayerPropertyValue(0), "Charleston rivers");
  EXPECT_EQ(h->LayerPropertyKey(999), "");
  EXPECT_EQ(h->LayerPropertiesTabCount(), 1);  // no tabs until the shell hosts them
  EXPECT_FALSE(h->LayerGeneralOpen());
  h->WaitForRender();
}

TEST(DeskHost, StyleRulesFlattenForAShell) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  fv::desk::test::Scratch scratch;
  const std::string rivers = scratch.Path("rivers.geojson");
  std::filesystem::copy_file(FV_FEATURE_RIVERS, rivers);
  EXPECT_EQ(h->Execute(std::string("overlay.toggle.") + fv::app::kGridTypeId), "");
  ASSERT_EQ(h->OpenOverlayFile(rivers), "");
  h->Tick();
  const int row = h->SourceLayerRow(0, 0);
  ASSERT_GT(h->RuleCount(row), 1);
  EXPECT_EQ(h->RuleCount(1 - row), 0);  // the grid has no rules
  int lines = -1;
  for (int i = 0; i < h->RuleCount(row); ++i)
    if (h->RuleName(row, i) == "Lines") lines = i;
  ASSERT_GE(lines, 0);
  EXPECT_EQ(h->RuleType(row, lines), "line");
  EXPECT_TRUE(h->RuleShown(row, lines));
  EXPECT_EQ(h->RuleName(row, 99), "");
  EXPECT_EQ(h->RuleTypeCount(), 4);
  EXPECT_EQ(h->RuleTypeName(3), "symbol");
  EXPECT_EQ(h->CurrentRule(), -1);

  EXPECT_EQ(h->SelectRule(row, lines), "");
  EXPECT_EQ(h->CurrentRule(), lines);
  EXPECT_EQ(h->RuleMenuEntryAt(0).id, "layers.rule.edit_style");
  ASSERT_GT(h->RuleMenuEntryCount(), 6);
  EXPECT_EQ(h->Execute("layers.rule.rename"), "");
  EXPECT_TRUE(h->Tick().rule_rename_requested);
  EXPECT_TRUE(h->TakeRuleRenameRequest());
  EXPECT_FALSE(h->TakeRuleRenameRequest());
  EXPECT_EQ(h->RenameRule(row, lines, "Rivers"), "");
  EXPECT_EQ(h->RuleName(row, lines), "Rivers");
  EXPECT_NE(h->RenameRule(row, lines, ""), "");

  EXPECT_EQ(h->Execute("layers.rule.edit_filter"), "");
  EXPECT_TRUE(h->TakeRuleFilterRequest());
  EXPECT_EQ(h->RuleFilterTitle(), "Rule Filter \u2014 Rivers (Charleston rivers)");
  EXPECT_EQ(h->SetQueryExpression(fv::desk::DeskHost::kQueryRule, R"([">",["get","depth"],7])"), "");
  EXPECT_EQ(h->VerifyQuery(fv::desk::DeskHost::kQueryRule), "2 of 3 features match");
  EXPECT_EQ(h->ApplyRuleFilter(), "");
  EXPECT_NE(h->RuleFilter(row, lines).find(R"([">",["get","depth"],7.0])"), std::string::npos);
  h->CloseRuleFilter();

  EXPECT_EQ(h->SetRuleShown(row, lines, false), "");
  EXPECT_FALSE(h->RuleShown(row, lines));
  EXPECT_EQ(h->AddRule(row, "Names", "symbol"), "");
  EXPECT_EQ(h->RuleName(row, 0), "Names");
  EXPECT_EQ(h->SetRuleType(row, 0, "circle"), "");
  EXPECT_EQ(h->RuleType(row, 0), "circle");
  EXPECT_EQ(h->MoveRule(row, 0, 1), "");
  EXPECT_EQ(h->RuleName(row, 1), "Names");
  EXPECT_EQ(h->DuplicateRule(row, 1), "");
  EXPECT_EQ(h->RuleName(row, 1), "Names copy");
  EXPECT_EQ(h->DeleteRule(row, 1), "");
  EXPECT_EQ(h->RuleName(row, 1), "Names");
  EXPECT_TRUE(h->LayerDirty(row));
  h->WaitForRender();
}

TEST(DeskHost, RuleStylePagesFlattenForAShell) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  fv::desk::test::Scratch scratch;
  const std::string rivers = scratch.Path("rivers.geojson");
  std::filesystem::copy_file(FV_FEATURE_RIVERS, rivers);
  ASSERT_EQ(h->OpenOverlayFile(rivers), "");
  h->Tick();
  const int row = h->SourceLayerRow(0, 0);
  ASSERT_EQ(h->AddRule(row, "Roads", "line"), "");
  EXPECT_EQ(h->Execute("layers.rule.edit_style"), "");
  EXPECT_TRUE(h->Tick().rule_style_requested);
  EXPECT_TRUE(h->TakeRuleStyleRequest());
  ASSERT_TRUE(h->RuleStyleOpen());
  EXPECT_EQ(h->RuleStyleTitle(), "Rule Style \u2014 Roads (Charleston rivers)");
  EXPECT_EQ(h->RuleStyleType(), "line");
  int width = -1;
  for (int k = 0; k < h->RuleStylePropertyCount(); ++k)
    if (h->RuleStylePropertyKey(k) == "line-width") width = k;
  ASSERT_GE(width, 0);
  EXPECT_EQ(h->RuleStylePropertyPage(width), "Line");
  EXPECT_EQ(h->RuleStylePropertyKind(width), 1);
  EXPECT_EQ(h->RuleStyleModeCount(width), 6);
  EXPECT_EQ(h->RuleStyleMode(width), 1);
  EXPECT_EQ(h->RuleStyleConstant(width), "2");

  EXPECT_EQ(h->SetRuleStyleMode(width, 3), "");  // by class
  EXPECT_EQ(h->RuleStyleFieldName(true, 0), "depth");
  EXPECT_EQ(h->SetRuleStyleField(width, "depth"), "");
  EXPECT_EQ(h->AddRuleStyleStop(width), "");
  EXPECT_EQ(h->SetRuleStyleStop(width, 0, "8", "5"), "");
  EXPECT_NE(h->SetRuleStyleStop(width, 0, "eight", "5"), "");
  EXPECT_EQ(h->RuleStyleStopKey(width, 0), "8");
  EXPECT_TRUE(h->RuleStyleDirty());
  EXPECT_NE(h->VerifyRuleStyleExpression(width, R"(["bogus"])"), "");
  EXPECT_EQ(h->ApplyRuleStyle(), "");
  EXPECT_FALSE(h->RuleStyleDirty());
  EXPECT_EQ(h->RuleStyleMode(width), 3);
  EXPECT_TRUE(h->LayerDirty(row));

  EXPECT_EQ(fv::desk::DeskHost::RuleColorRGBA("#1e5ac8", 0), 0x1e5ac8ffu);
  EXPECT_EQ(fv::desk::DeskHost::RuleColorRGBA("nope", 7), 7u);
  EXPECT_EQ(fv::desk::DeskHost::RuleColorText(0x1e5ac8ffu), "#1e5ac8");
  EXPECT_EQ(fv::desk::DeskHost::RuleColorText(0x1e5ac880u), "rgba(30, 90, 200, 0.502)");
  EXPECT_FALSE(h->RuleStylePropertyIcons(width));
  h->CloseRuleStyle();
  EXPECT_FALSE(h->RuleStyleOpen());

  // A symbol rule's icon property offers the builtin icons, with previews.
  ASSERT_EQ(h->AddRule(row, "Marks", "symbol"), "");
  EXPECT_EQ(h->Execute("layers.rule.edit_style"), "");
  ASSERT_TRUE(h->RuleStyleOpen());
  ASSERT_EQ(h->RuleStylePropertyKey(0), "icon-image");
  EXPECT_TRUE(h->RuleStylePropertyIcons(0));
  EXPECT_EQ(h->RuleStylePropertyChoiceCount(0), h->RuleIconCount());
  EXPECT_EQ(h->RuleIconName(-1), "");
  std::vector<uint8_t> icon(16 * 16 * 4);
  EXPECT_TRUE(h->CopyRuleIcon(h->RuleIconName(0), 16, 0x000000ffu, icon.data(), icon.size()));
  EXPECT_FALSE(h->CopyRuleIcon(h->RuleIconName(0), 17, 0x000000ffu, icon.data(), icon.size()));
  EXPECT_EQ(h->SetRuleStyleMode(0, 1), "");
  EXPECT_EQ(h->RuleStyleConstant(0), "circle");
  EXPECT_EQ(h->SetRuleStyleConstant(0, "restaurant"), "");
  EXPECT_EQ(h->ApplyRuleStyle(), "");
  EXPECT_EQ(h->RuleStyleConstant(0), "restaurant");
  h->CloseRuleStyle();
  h->WaitForRender();
}

TEST(DeskHost, DisplaySelectionAndQueriesThroughTheHost) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  h->SetPropertiesTabs(true);
  fv::desk::test::Scratch scratch;
  const std::string rivers = scratch.Path("rivers.geojson");
  std::filesystem::copy_file(FV_FEATURE_RIVERS, rivers);
  ASSERT_EQ(h->OpenOverlayFile(rivers), "");
  h->Tick();
  constexpr int kDef = fv::desk::DeskHost::kQueryDefinition;
  constexpr int kSel = fv::desk::DeskHost::kQuerySelect;

  // Select by Attributes.
  EXPECT_FALSE(h->QueryOpen(kSel));
  EXPECT_EQ(h->Execute("layers.select_by_attributes"), "");
  EXPECT_TRUE(h->Tick().select_requested);
  EXPECT_TRUE(h->TakeSelectByAttributesRequest());
  EXPECT_EQ(h->SelectByAttributesTitle(), "Select by Attributes \u2014 Charleston rivers");
  ASSERT_TRUE(h->QueryOpen(kSel));
  EXPECT_EQ(h->QueryFieldCount(kSel), 3);
  EXPECT_EQ(h->QueryFieldTitle(kSel, 2), "Average flow");
  EXPECT_EQ(h->QueryOpCount(), 9);
  EXPECT_EQ(h->QueryOpTitle(6), "contains");
  EXPECT_FALSE(h->QueryOpTakesValue(7));
  EXPECT_EQ(h->SelectionMethodTitle(0), "Create a new selection");
  const int c = h->AddQueryClause(kSel);
  ASSERT_EQ(c, 0);
  EXPECT_EQ(h->SetQueryClause(kSel, c, "flow", static_cast<int>(fv::desk::QueryOp::kGreaterEqual), "40"), "");
  EXPECT_EQ(h->QueryClauseOp(kSel, c), static_cast<int>(fv::desk::QueryOp::kGreaterEqual));
  EXPECT_EQ(h->QueryText(kSel), "flow \u2265 40");
  EXPECT_EQ(h->VerifyQuery(kSel), "2 of 3 features match");
  EXPECT_EQ(h->QuerySampleValues(kSel, "depth"), "6\n9\n12");
  EXPECT_EQ(h->ApplySelectByAttributes(0), "");
  EXPECT_EQ(h->SelectByAttributesSelectedCount(), 2);
  EXPECT_EQ(h->SetQueryClause(kSel, c, "flow", static_cast<int>(fv::desk::QueryOp::kLess), ""), "");
  EXPECT_EQ(h->QueryExpression(kSel), "");
  EXPECT_NE(h->QueryExpressionError(kSel), "");
  EXPECT_NE(h->ApplySelectByAttributes(0), "");

  // The Properties tabs.
  EXPECT_EQ(h->Execute("layers.properties"), "");
  h->Tick();
  ASSERT_TRUE(h->LayerDisplayOpen());
  EXPECT_TRUE(h->LayerDisplayHasOpacity());
  EXPECT_EQ(h->LayerDisplayOpacity(), 100);
  EXPECT_EQ(h->LayerDisplayFieldName(1), "depth");
  EXPECT_EQ(h->LayerDisplayMapTipField(), "");
  EXPECT_NE(h->SetLayerDisplay(50, "nope", ""), "");
  EXPECT_EQ(h->SetLayerDisplay(50, "depth", "name"), "");
  ASSERT_TRUE(h->LayerSelectionOpen());
  EXPECT_TRUE(h->LayerSelectionUsesDefault());
  EXPECT_EQ(h->LayerSelectionColor(), 0xffc800ffu);
  EXPECT_EQ(h->LayerSelectionCount(), 2);
  EXPECT_EQ(h->SetLayerSelection(false, 0x00c8ffffu, 3), "");
  ASSERT_TRUE(h->QueryOpen(kDef));
  EXPECT_EQ(h->QueryClauseCount(kDef), 0);
  EXPECT_EQ(h->SetQueryExpression(kDef, R"(["any", ["has", "name"], ["==", ["get", "depth"], 6]])"), "");
  EXPECT_FALSE(h->QueryIsCustom(kDef));
  EXPECT_TRUE(h->QueryMatchAny(kDef));
  EXPECT_EQ(h->QueryClauseField(kDef, 1), "depth");
  EXPECT_EQ(h->QueryClauseValue(kDef, 1), "6");
  EXPECT_EQ(h->RemoveQueryClause(kDef, 0), "");
  EXPECT_EQ(h->VerifyQuery(kDef), "1 of 3 features matches");
  EXPECT_TRUE(h->LayerPropertiesDirty());
  EXPECT_EQ(h->ApplyLayerProperties(), "");
  EXPECT_FALSE(h->LayerPropertiesDirty());
  EXPECT_EQ(h->LayerDisplayOpacity(), 50);
  EXPECT_EQ(h->LayerDisplayHyperlinkField(), "name");
  EXPECT_FALSE(h->LayerSelectionUsesDefault());
  EXPECT_EQ(h->LayerSelectionWidth(), 3);
  EXPECT_EQ(h->LayerSelectionCount(), 0);  // the query hides both selected rivers
  EXPECT_EQ(h->QueryExpression(kDef), R"(["==",["get","depth"],6.0])");

  h->CloseSelectByAttributes();
  EXPECT_FALSE(h->QueryOpen(kSel));
  h->CloseLayerProperties();
  EXPECT_FALSE(h->QueryOpen(kDef));
  h->WaitForRender();
}

TEST(DeskHost, PropertiesTabsFlattenForAShell) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  h->SetPropertiesTabs(true);
  fv::desk::test::Scratch scratch;
  const std::string rivers = scratch.Path("rivers.geojson");
  std::filesystem::copy_file(FV_FEATURE_RIVERS, rivers);
  ASSERT_EQ(h->OpenOverlayFile(rivers), "");
  h->Tick();

  EXPECT_EQ(h->Execute("overlay.style"), "");
  const fv::desk::HostTick t = h->Tick();
  EXPECT_TRUE(t.properties_requested);
  EXPECT_FALSE(t.style_requested);
  ASSERT_EQ(h->LayerPropertiesTabCount(), 8);
  EXPECT_EQ(h->LayerPropertiesTabTitle(0), "Source");
  EXPECT_EQ(h->LayerPropertiesTabTitle(2), "Display");
  EXPECT_EQ(h->LayerPropertiesTabTitle(5), "Fields");
  EXPECT_EQ(h->LayerPropertiesTabTitle(7), "Definition Query");
  EXPECT_EQ(h->LayerPropertiesTabAt(8), -1);
  EXPECT_EQ(h->LayerPropertiesTab(), static_cast<int>(fv::desk::PropertiesTab::kSymbology));
  EXPECT_TRUE(h->LayerStyleOpen());
  EXPECT_TRUE(h->LayerFieldsOpen());

  ASSERT_TRUE(h->LayerGeneralOpen());
  EXPECT_EQ(h->LayerGeneralName(), "Charleston rivers");
  EXPECT_EQ(h->LayerGeneralMinScale(), "");
  EXPECT_NE(h->SetLayerGeneral("Rivers", "", "", "huge", ""), "");
  EXPECT_NE(h->SetLayerGeneral("Rivers", "", "", "1:10,000", "1:50,000"), "");
  EXPECT_FALSE(h->LayerPropertiesDirty());
  EXPECT_EQ(h->SetLayerGeneral("Rivers", "Three rivers", "USGS", "1:500000", "10000"), "");
  EXPECT_EQ(h->LayerGeneralMinScale(), "1:500,000");
  EXPECT_EQ(h->LayerGeneralMaxScale(), "1:10,000");
  EXPECT_TRUE(h->LayerPropertiesDirty());
  EXPECT_EQ(h->ApplyLayerProperties(), "");
  EXPECT_FALSE(h->LayerPropertiesDirty());
  EXPECT_TRUE(h->Tick().layers_changed);
  EXPECT_EQ(h->LayerName(0), "Rivers");
  EXPECT_EQ(h->LayerPropertiesTitle(), "Layer Properties — Rivers");

  EXPECT_EQ(h->SetLayerGeneral("Rivers 2", "", "", "", ""), "");
  EXPECT_EQ(h->RevertLayerProperties(), "");
  EXPECT_EQ(h->LayerGeneralName(), "Rivers");
  h->CloseLayerProperties();
  EXPECT_FALSE(h->LayerGeneralOpen());
  EXPECT_FALSE(h->LayerStyleOpen());
  EXPECT_EQ(h->LayerPropertiesTabCount(), 1);
  h->WaitForRender();
}

TEST(DeskHost, FeatureFormAndTableFlattenForAShell) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  fv::desk::test::Scratch scratch;
  const std::string rivers = scratch.Path("rivers.geojson");
  std::filesystem::copy_file(FV_FEATURE_RIVERS, rivers);
  ASSERT_EQ(h->OpenOverlayFile(rivers), "");
  h->Tick();
  EXPECT_FALSE(h->AttributeTableOpen());

  EXPECT_EQ(h->Execute("overlay.attribute_table"), "");
  const fv::desk::HostTick t = h->Tick();
  EXPECT_TRUE(t.table_requested);
  EXPECT_TRUE(t.features_changed);
  EXPECT_TRUE(h->TakeAttributeTableRequest());
  EXPECT_EQ(h->AttributeTableTitle(), "Charleston rivers");
  ASSERT_EQ(h->TableColumnCount(), 3);
  EXPECT_EQ(h->TableColumnTitle(1), "Depth (m)");
  EXPECT_TRUE(h->TableColumnNumeric(1));
  ASSERT_EQ(h->TableRowCount(), 3);
  EXPECT_EQ(h->TableCell(0, 0), "Cooper River");
  EXPECT_EQ(h->SelectedTableRow(), -1);

  h->SortTable(1, true);
  EXPECT_EQ(h->TableSortColumn(), 1);
  EXPECT_EQ(h->SelectTableRow(2), "");
  EXPECT_EQ(h->TableCell(h->SelectedTableRow(), 0), "Cooper River");  // the deepest
  EXPECT_TRUE(h->Tick().features_changed);

  EXPECT_EQ(h->EditTableRow(2), "");
  EXPECT_TRUE(h->Tick().form_requested);
  EXPECT_TRUE(h->TakeFeatureFormRequest());
  EXPECT_EQ(h->FeatureFormTitle(), "Edit Feature — Cooper River");
  ASSERT_EQ(h->FormFieldCount(), 3);
  EXPECT_EQ(h->FormFieldControl(1), static_cast<int>(fv::desk::FormControl::kNumber));
  EXPECT_EQ(h->FormFieldUnit(1), "m");
  EXPECT_EQ(h->FormFieldText(1), "12");
  EXPECT_EQ(h->SetFormFieldText(1, "-1"), "");
  EXPECT_NE(h->ApplyFeatureForm(), "");
  EXPECT_EQ(h->FormFieldError(1), "\"Depth\" is below its minimum");
  EXPECT_EQ(h->SetFormFieldText(1, "13.5"), "");
  EXPECT_TRUE(h->FeatureFormDirty());
  EXPECT_EQ(h->ApplyFeatureForm(), "");
  EXPECT_FALSE(h->FeatureFormDirty());
  EXPECT_EQ(h->TableCell(h->SelectedTableRow(), 1), "13.5");
  EXPECT_TRUE(h->Tick().redraw);

  h->CloseFeatureForm();
  h->CloseAttributeTable();
  EXPECT_FALSE(h->FeatureFormOpen());
  EXPECT_EQ(h->TableRowCount(), 0);
  EXPECT_EQ(h->FormFieldText(0), "");
  h->WaitForRender();
}

TEST(DeskHost, LayerStyleFlattensForAShell) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  fv::desk::test::Scratch scratch;
  const std::string rivers = scratch.Path("rivers.geojson");
  std::filesystem::copy_file(FV_FEATURE_RIVERS, rivers);
  ASSERT_EQ(h->OpenOverlayFile(rivers), "");
  h->Tick();
  EXPECT_FALSE(h->LayerStyleOpen());

  EXPECT_EQ(h->Execute("overlay.style"), "");
  const fv::desk::HostTick t = h->Tick();
  EXPECT_TRUE(t.style_requested);
  EXPECT_TRUE(t.features_changed);
  EXPECT_TRUE(h->TakeLayerStyleRequest());
  EXPECT_FALSE(h->TakeLayerStyleRequest());
  EXPECT_EQ(h->LayerStyleTitle(), "Layer Style — Charleston rivers");
  EXPECT_FALSE(h->LayerStyleIsFeature());
  EXPECT_EQ(h->StyleRenderer(), 0);
  ASSERT_EQ(h->StyleEntryCount(), 1);
  // Lines: colour, width, pattern, casing, casing width.
  ASSERT_EQ(h->StylePropertyCount(), 5);
  EXPECT_EQ(h->StylePropertyGroup(0), "Line");
  EXPECT_EQ(h->StylePropertyKind(2), 2);
  EXPECT_EQ(h->StylePropertyChoice(2, 1), "dash");

  EXPECT_EQ(h->SetStyleRenderer(2), "");
  ASSERT_EQ(h->StyleFieldCount(), 2);
  EXPECT_EQ(h->StyleFieldTitle(1), "Average flow");
  EXPECT_EQ(h->SetStyleField("flow"), "");
  EXPECT_EQ(h->ClassifyStyle(3, 0, 0), "");
  ASSERT_EQ(h->StyleEntryCount(), 4);
  EXPECT_TRUE(h->StyleEntryIsOther(3));
  EXPECT_EQ(h->StyleEntryValue(0), "25");
  EXPECT_EQ(h->SetStyleColor(1, 0, 0x11223344u), "");
  EXPECT_EQ(h->StyleColor(1, 0), 0x11223344u);
  EXPECT_EQ(h->SetStyleColor(1, 0, 0x112233ffu), "");
  EXPECT_EQ(h->SetStyleNumber(1, 1, 6.5), "");
  EXPECT_DOUBLE_EQ(h->StyleNumber(1, 1), 6.5);
  EXPECT_NE(h->SetStyleNumber(1, 1, -1), "");
  EXPECT_EQ(h->SetStyleChoice(1, 2, 1), "");
  EXPECT_EQ(h->StyleChoice(1, 2), 1);
  EXPECT_EQ(h->StyleLabelFieldCount(), 3);
  EXPECT_EQ(h->SetStyleLabel("name", 14), "");
  EXPECT_EQ(h->StyleLabelField(), "name");

  std::vector<uint8_t> px(32 * 16 * 4);
  EXPECT_TRUE(h->CopyStyleSwatch(1, 32, 16, 1.0, px.data(), px.size()));
  EXPECT_FALSE(h->CopyStyleSwatch(1, 32, 16, 1.0, px.data(), px.size() - 1));
  bool coloured = false;
  for (size_t i = 0; i < px.size(); i += 4) coloured = coloured || (px[i] == 0x11 && px[i + 1] == 0x22);
  EXPECT_TRUE(coloured);

  EXPECT_TRUE(h->LayerStyleDirty());
  EXPECT_EQ(h->ApplyLayerStyle(), "");
  EXPECT_FALSE(h->LayerStyleDirty());
  EXPECT_TRUE(h->Tick().redraw);
  h->CloseLayerStyle();
  EXPECT_FALSE(h->LayerStyleOpen());
  EXPECT_TRUE(h->Tick().features_changed);
  h->WaitForRender();
}

TEST(DeskHost, LayerFieldsAndNewLayerFlattenForAShell) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  fv::desk::test::Scratch scratch;
  const std::string rivers = scratch.Path("rivers.geojson");
  std::filesystem::copy_file(FV_FEATURE_RIVERS, rivers);
  ASSERT_EQ(h->OpenOverlayFile(rivers), "");
  h->Tick();

  EXPECT_EQ(h->Execute("overlay.fields"), "");
  const fv::desk::HostTick t = h->Tick();
  EXPECT_TRUE(t.fields_requested);
  EXPECT_TRUE(h->TakeLayerFieldsRequest());
  EXPECT_FALSE(h->TakeLayerFieldsRequest());
  EXPECT_EQ(h->LayerFieldsTitle(), "Layer Fields — Charleston rivers");
  ASSERT_EQ(h->LayerFieldCount(), 3);
  EXPECT_EQ(h->FieldTypeTitle(h->LayerFieldType(1)), "Decimal number");
  EXPECT_EQ(h->FieldRoleTitle(h->LayerFieldRole(1)), "Measurement");
  EXPECT_EQ(h->LayerFieldUnit(1), "m");
  EXPECT_EQ(h->LayerFieldMin(1), "0");
  EXPECT_EQ(h->LayerFieldMax(1), "");
  EXPECT_TRUE(h->LayerFieldRequired(0));

  // depth becomes a whole-number "depth_ft" with a maximum; a pick-list field is added.
  EXPECT_EQ(h->SetLayerField(1, "depth_ft", 1, 5, "Depth", "", "ft", false, "", "0", "x", ""),
            "the maximum needs a number");
  EXPECT_EQ(h->SetLayerField(1, "depth_ft", 1, 5, "Depth", "", "ft", false, "", "0", "200", ""), "");
  EXPECT_EQ(h->LayerFieldOriginalName(1), "depth");
  const int kind = h->AddLayerField();
  EXPECT_EQ(kind, 3);
  EXPECT_EQ(h->SetLayerField(kind, "kind", 0, 4, "Kind", "", "", false, "tidal", "", "",
                             "tidal = Tidal\nfresh = Fresh water"), "");
  EXPECT_EQ(h->LayerFieldChoices(kind), "tidal = Tidal\nfresh = Fresh water");
  EXPECT_EQ(h->LayerFieldDefault(kind), "tidal");
  EXPECT_EQ(h->MoveLayerField(kind, 1), "");
  EXPECT_EQ(h->LayerFieldName(1), "kind");
  EXPECT_TRUE(h->LayerFieldsDirty());
  EXPECT_EQ(h->RemoveLayerField(3), "");  // flow
  EXPECT_NE(h->LayerFieldsLoss().find("\"flow\""), std::string::npos);
  EXPECT_EQ(h->ApplyLayerFields(), "");
  EXPECT_FALSE(h->LayerFieldsDirty());
  ASSERT_EQ(h->LayerFieldCount(), 3);
  EXPECT_EQ(h->LayerFieldName(2), "depth_ft");
  EXPECT_TRUE(h->Tick().features_changed);
  h->CloseLayerFields();
  EXPECT_FALSE(h->LayerFieldsOpen());

  EXPECT_EQ(h->Execute("overlay.new_layer"), "");
  EXPECT_TRUE(h->Tick().new_layer_requested);
  EXPECT_TRUE(h->TakeNewLayerRequest());
  ASSERT_EQ(h->NewLayerTemplateCount(), 4);
  EXPECT_EQ(h->SetNewLayerTemplate(1), "");
  EXPECT_EQ(h->NewLayerName(), "Historical monuments");
  EXPECT_EQ(h->NewLayerGeometryTitle(h->NewLayerGeometry()), "Point");
  EXPECT_NE(h->NewLayerFieldSummary().find("Date built \xe2\x80\x94 Date"), std::string::npos);
  EXPECT_EQ(h->CreateNewLayer(), "choose where to save the layer");
  h->SetNewLayerPath(scratch.Path("monuments"));
  EXPECT_EQ(h->SetNewLayerFormat(1), "");
  EXPECT_EQ(h->NewLayerPath(), scratch.Path("monuments.geojson"));
  EXPECT_EQ(h->CreateNewLayer(), "");
  EXPECT_FALSE(h->NewLayerOpen());
  EXPECT_TRUE(std::filesystem::exists(scratch.Path("monuments.geojson")));
}

TEST(DeskHost, MapMenuFlattensAndRunsGetInfoAndEditRoute) {
  HostRef h;
  h->Resize(200, 100, 1.0, 0.25);
  const std::string route_mode = std::string("editor.mode.") + fv::RouteOverlay::kTypeId;
  ASSERT_EQ(h->Execute(route_mode), "");
  h->Tick();
  h->WaitForRender();
  h->Tick();  // the route now has a projection to place clicks with
  ASSERT_TRUE(h->KeyDown('A', 'a', false, false, false, false));
  h->PointerDown(40, 50);
  h->PointerUp(40, 50);
  h->PointerDown(160, 50);
  h->PointerUp(160, 50);
  ASSERT_EQ(h->Execute(route_mode), "");  // leaves the editor
  ASSERT_FALSE(h->IsChecked(route_mode));

  EXPECT_EQ(h->OpenMapMenu(100, 95), 0);  // no base map drawn, so no base-map Get Info either
  const int n = h->OpenMapMenu(100, 50);
  ASSERT_GT(n, 0);
  int info = -1, edit = -1;
  for (int i = 0; i < n; ++i) {
    const fv::desk::HostMenuEntry e = h->MapMenuEntryAt(i);
    EXPECT_EQ(e.depth, 0);
    if (e.label == "Route Info\u2026") info = i;
    if (e.label == "Edit Route\u2026") edit = i;
  }
  ASSERT_GE(info, 0);
  ASSERT_GE(edit, 0);
  EXPECT_EQ(h->MapMenuEntryAt(info).kind, fv::desk::kMenuCommand);
  EXPECT_TRUE(h->MapMenuEntryEnabled(info));
  h->RunMapMenuEntry(info);
  EXPECT_TRUE(h->Tick().info_requested);
  EXPECT_TRUE(h->TakeItemInfoRequest());
  EXPECT_FALSE(h->TakeItemInfoRequest());
  EXPECT_FALSE(h->ItemInfoTitle().empty());
  ASSERT_GT(h->ItemInfoCount(), 0);
  EXPECT_EQ(h->ItemInfoSection(0), "Route");
  EXPECT_EQ(h->ItemInfoKey(0), "Name");
  EXPECT_EQ(h->ItemInfoValue(-1), "");

  // The menu is spent once run; Edit Route… needs a fresh one.
  h->RunMapMenuEntry(edit);
  EXPECT_FALSE(h->IsChecked(route_mode));
  ASSERT_GT(h->OpenMapMenu(100, 50), edit);
  h->RunMapMenuEntry(edit);
  EXPECT_TRUE(h->IsChecked(route_mode));
}

namespace {

/// The labels of the kept map menu, `depth` prefixed as that many '>'.
std::vector<std::string> MapMenuLabels(DeskHost* h, int n) {
  std::vector<std::string> out;
  for (int i = 0; i < n; ++i) {
    const HostMenuEntry e = h->MapMenuEntryAt(i);
    if (e.kind == fv::desk::kMenuSeparator) continue;
    out.push_back(std::string(static_cast<size_t>(e.depth), '>') + e.label);
  }
  return out;
}

/// The index of the kept map menu entry labelled `label`, or -1.
int MapMenuIndex(DeskHost* h, int n, const std::string& label) {
  for (int i = 0; i < n; ++i)
    if (h->MapMenuEntryAt(i).label == label) return i;
  return -1;
}

int32_t E7(double d) { return static_cast<int32_t>(std::lround(d * 1e7)); }

/// A one-road graph on latitude 33 from 80.05 W to 79.95 W: "Ocean Course Dr",
/// residential, both ways. Saved to `path`.
void SaveOneRoadGraph(const std::string& path) {
  using fv::routing::RoadArc;
  fv::routing::RoadGraph g;
  g.mutable_nodes() = {{E7(33.0), E7(-80.05), 11}, {E7(33.0), E7(-79.95), 12}};
  g.mutable_names() = {"", "Ocean Course Dr"};
  g.mutable_arc_begin() = {0, 1, 2};
  RoadArc a;
  a.klass = fv::routing::RoadClass::kResidential;
  a.name = 1;
  a.speed_kph = 40;
  a.length_m = static_cast<float>(fv::routing::GreatCircleMeters(33.0, -80.05, 33.0, -79.95));
  RoadArc fwd = a, rev = a;
  fwd.target = 1;
  fwd.flags = fv::routing::kArcForward | fv::routing::kArcBackward;
  rev.target = 0;
  rev.flags = fv::routing::kArcForward | fv::routing::kArcBackward | fv::routing::kArcGeomReversed;
  g.mutable_arcs() = {fwd, rev};
  g.Finalize();
  ASSERT_TRUE(g.Save(path).ok());
}

}  // namespace

TEST_F(DeskHostStub, TheBaseMapAloneIsOneItemNamedForTheMapType) {
  Scratch dir;
  const std::string path = MakeCatalog(dir);
  HostRef h;
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(33, -80, 6e5);
  Settle(h.host);
  const int n = h->OpenMapMenu(200, 150);
  EXPECT_EQ(MapMenuLabels(h.host, n), (std::vector<std::string>{"Raster Info\u2026"}));
  ASSERT_EQ(n, 1);
  h->RunMapMenuEntry(0);
  ASSERT_TRUE(h->TakeItemInfoRequest());
  ASSERT_GT(h->ItemInfoCount(), 0);
  EXPECT_EQ(h->ItemInfoSection(0), "Location");
  for (int i = 0; i < h->ItemInfoCount(); ++i)
    EXPECT_NE(h->ItemInfoSection(i), "Road network") << h->ItemInfoKey(i);
}

TEST_F(DeskHostStub, ALoadedRoadGraphIsItsOwnSourceBetweenOverlaysAndTheBaseMap) {
  Scratch dir;
  EmptyIni ini(dir);
  const std::string graph = dir.Path("one-road.fvroad");
  SaveOneRoadGraph(graph);
  const std::string path = MakeCatalog(dir);
  fv::desk::UserSettings user;
  user.Set("routing.graph", graph);
  ASSERT_TRUE(user.Save(dir.Path("user-settings.json")).ok());
  HostRef h;
  ASSERT_EQ(h->LoadSettings(dir.Path("user-settings.json")), "");
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(33, -80, 6e5);
  Settle(h.host);

  // Configured but not loaded: a right click does not load the graph.
  int n = h->OpenMapMenu(200, 150);
  EXPECT_EQ(MapMenuLabels(h.host, n), (std::vector<std::string>{"Raster Info\u2026"}));

  // A route along the road, then Follow Roads, which loads the graph.
  const std::string route_mode = std::string("editor.mode.") + fv::RouteOverlay::kTypeId;
  ASSERT_EQ(h->Execute(route_mode), "");
  Settle(h.host);
  ASSERT_TRUE(h->KeyDown('A', 'a', false, false, false, false));
  h->PointerDown(150, 150);
  h->PointerUp(150, 150);
  h->PointerDown(250, 150);
  h->PointerUp(250, 150);
  ASSERT_TRUE(h->KeyDown('R', 'r', false, false, false, false));
  ASSERT_EQ(h->Execute(route_mode), "");
  Settle(h.host);

  n = h->OpenMapMenu(200, 150);
  const std::vector<std::string> labels = MapMenuLabels(h.host, n);
  const std::vector<std::string> info(std::find(labels.begin(), labels.end(), "Get Info"),
                                      labels.end());
  EXPECT_EQ(info, (std::vector<std::string>{"Get Info", ">Route\u2026", ">Road Network\u2026",
                                            ">Raster\u2026"}));
  const int road = MapMenuIndex(h.host, n, "Road Network\u2026");
  ASSERT_GE(road, 0);
  h->RunMapMenuEntry(road);
  ASSERT_TRUE(h->TakeItemInfoRequest());
  EXPECT_EQ(h->ItemInfoTitle(), "Ocean Course Dr");
  std::vector<std::string> rows;
  for (int i = 0; i < h->ItemInfoCount(); ++i)
    rows.push_back(h->ItemInfoSection(i) + "/" + h->ItemInfoKey(i) + "=" + h->ItemInfoValue(i));
  ASSERT_GE(rows.size(), 3u);
  EXPECT_EQ(rows[0].rfind("Location/Position=", 0), 0u) << rows[0];
  EXPECT_EQ(rows[1], "Road network/Name=Ocean Course Dr");
  EXPECT_EQ(rows[2], "Road network/Class=residential");
  EXPECT_EQ(rows.back(), "Road network/Graph file=" + graph);

  // Off the road: the graph has nothing within reach, so it takes no part.
  n = h->OpenMapMenu(200, 40);
  const std::vector<std::string> far = MapMenuLabels(h.host, n);
  EXPECT_EQ(std::find(far.begin(), far.end(), "Road Network\u2026"), far.end());
  EXPECT_EQ(std::find(far.begin(), far.end(), ">Road Network\u2026"), far.end());
}

// MARK: Magnifier

namespace {

/// Ticks until both workers are idle and the lens frame for the current view is shown.
HostTick SettleLens(DeskHost* host) {
  HostTick t = host->Tick();
  host->WaitForRender();
  const HostTick u = host->Tick();
  t.lens_frame |= u.lens_frame;
  t.redraw |= u.redraw;
  return t;
}

}  // namespace

TEST_F(DeskHostDrawn, TheLensDrawsTheNextFinerChartAboutItsCentre) {
  Scratch dir;
  const std::string path = MakeCatalog(dir);
  HostRef h;
  h->Resize(400, 300, 2.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 1e6);
  ASSERT_EQ(h->StatusProduct(), "cadrg S2");
  Settle(h.host);
  EXPECT_FALSE(h->HasLensFrame());
  EXPECT_EQ(h->LensLabel(), "");

  h->SetLensVisible(true);
  EXPECT_TRUE(SettleLens(h.host).lens_frame);
  ASSERT_TRUE(h->HasLensFrame());
  EXPECT_DOUBLE_EQ(h->LensDiameter(), 60.0);  // 20% of 300
  EXPECT_DOUBLE_EQ(h->LensFrameSide(), 78.0);  // plus 15% each side
  EXPECT_EQ(h->LensFrameWidth(), 156);
  EXPECT_EQ(h->LensFrameHeight(), 156);
  EXPECT_EQ(h->LensLabel(), "1:500,000 · cadrg S3");
  std::vector<uint8_t> px(156 * 156 * 4);
  EXPECT_FALSE(h->CopyLensFrame(px.data(), px.size() - 1));
  ASSERT_TRUE(h->CopyLensFrame(px.data(), px.size()));
  EXPECT_EQ(px[(78u * 156u + 78u) * 4u + 2], 200);  // the stub colour: the base map drew

  // The main frame is untouched by the lens.
  EXPECT_EQ(h->FrameWidth(), 800);
  EXPECT_EQ(h->StatusProduct(), "cadrg S2");

  EXPECT_TRUE(h->StepLens(1));
  EXPECT_TRUE(SettleLens(h.host).lens_frame);
  EXPECT_EQ(h->LensLabel(), "1:250,000 · cadrg S3");
  h->SetLensChartMode(1);
  EXPECT_TRUE(SettleLens(h.host).lens_frame);
  EXPECT_EQ(h->LensLabel(), "1:250,000 · cadrg S2");

  // Nothing changed: no new lens frame.
  EXPECT_FALSE(SettleLens(h.host).lens_frame);
}

TEST_F(DeskHostDrawn, TheLensRedrawsWhenMovedOrWhenTheMapMoves) {
  Scratch dir;
  const std::string path = MakeCatalog(dir);
  HostRef h;
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 1e6);
  h->SetLensVisible(true);
  ASSERT_TRUE(SettleLens(h.host).lens_frame);

  EXPECT_TRUE(h->LensHit(h->LensCenterX() + 25, h->LensCenterY()));
  EXPECT_FALSE(h->LensHit(h->LensCenterX() + 35, h->LensCenterY()));
  h->MoveLens(100, 100);
  EXPECT_DOUBLE_EQ(h->LensCenterX(), 100);
  EXPECT_TRUE(SettleLens(h.host).lens_frame);
  // Pulled back inside the window, collar and all.
  h->MoveLens(0, 0);
  EXPECT_DOUBLE_EQ(h->LensOuterDiameter(), 78);
  EXPECT_DOUBLE_EQ(h->LensCenterX(), 39);
  EXPECT_DOUBLE_EQ(h->LensCenterY(), 39);
  EXPECT_TRUE(SettleLens(h.host).lens_frame);

  // The lens stays put in the window while the map pans under it.
  h->PointerDown(300, 200);
  h->PointerDrag(320, 200);
  h->PointerUp(320, 200);
  EXPECT_TRUE(SettleLens(h.host).lens_frame);
  EXPECT_DOUBLE_EQ(h->LensCenterX(), 39);

  // A toggled overlay redraws the lens too.
  ASSERT_EQ(h->Execute("overlay.toggle.fv.grid"), "");
  EXPECT_TRUE(SettleLens(h.host).lens_frame);

  // Hidden: the frame goes; shown again, a fresh one is drawn.
  h->SetLensVisible(false);
  SettleLens(h.host);
  EXPECT_FALSE(h->HasLensFrame());
  EXPECT_EQ(h->LensLabel(), "");
  h->SetLensVisible(true);
  EXPECT_TRUE(SettleLens(h.host).lens_frame);
  EXPECT_TRUE(h->HasLensFrame());
}

TEST_F(DeskHostDrawn, TheMagnifierCommandAndOptionsPageDriveTheLens) {
  Scratch dir;
  EmptyIni ini(dir);
  const std::string path = MakeCatalog(dir);
  HostRef h;
  ASSERT_EQ(h->LoadSettings(dir.Path("user-settings.json")), "");
  h->Resize(400, 300, 1.0, 0.25);
  ASSERT_EQ(h->OpenCatalog(path), "");
  h->GoTo(32.5, -80.5, 1e6);

  ASSERT_EQ(h->Execute("map.magnifier"), "");
  EXPECT_TRUE(h->LensVisible());
  EXPECT_TRUE(h->IsChecked("map.magnifier"));
  ASSERT_TRUE(SettleLens(h.host).lens_frame);
  EXPECT_EQ(h->LensLabel(), "1:500,000 · cadrg S3");

  ASSERT_EQ(h->Execute("map.options"), "");
  EXPECT_TRUE(h->Tick().options_requested);
  ASSERT_EQ(h->TakeOptionsRequest(), fv::desk::kOptionsMap);
  const int kind = fv::desk::kOptionsMap;
  const int page = PageWith(h.host, kind, "magnifier.chart");
  ASSERT_GE(page, 0);
  ASSERT_EQ(h->SetOptionValue(kind, page, "magnifier.chart", "1"), "");
  ASSERT_EQ(h->SetOptionValue(kind, page, "magnifier.zoom", "2"), "");
  ASSERT_EQ(h->ApplyOptions(kind), "");
  EXPECT_EQ(h->LensChartMode(), 1);
  EXPECT_DOUBLE_EQ(h->LensMagnification(), 8.0);
  EXPECT_TRUE(SettleLens(h.host).lens_frame);
  EXPECT_EQ(h->LensLabel(), "1:125,000 · cadrg S2");
  h->CloseOptions(kind);

  ASSERT_EQ(h->Execute("map.magnifier"), "");
  EXPECT_FALSE(h->LensVisible());
  EXPECT_FALSE(h->IsChecked("map.magnifier"));
}
