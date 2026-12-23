// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>

#include "dem_fixture.h"
#include "fv_desk_catalog_build.h"
#include "fv_desk_fake.h"
#include "fv_desk_map_options.h"
#include "fv_desk_user_settings.h"
#include "fv_map_enums.h"
#include "fvkit/app/capabilities.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/feature/feature_source.h"
#include "fvkit/formats/registry.h"
#include "fv_route_edit.h"
#include "fv_route_overlay.h"
#include "fvkit/overlay/contour_overlay.h"
#include "fvkit/overlay/feature_overlay.h"
#include "fvkit/overlay/ta_mask_overlay.h"
#include "fvkit/overlay/point_overlay.h"
#include "fvkit/raster.h"
#include "scratch.h"
#include "stub_formats.h"

using fv::GeoPoint;
using fv::GeoRect;
using fv::app::FlowResult;
using fv::desk::FakeDesk;
using fv::desk::Menu;
using fv::desk::MenuItem;
using fv::desk::Workspace;
using fv::desk::test::Frame;
using fv::desk::test::Scratch;
using fv::desk::test::StubEnumerator;
using fv::desk::test::StubFrames;

namespace {

/// Catalogs whose frames come from stub enumerators named after real formats.
/// No file is opened by a scan, and nothing here can draw.
class DeskTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fv::ClearFormatRegistryForTest();
    const GeoRect wide{{30, -82}, {34, -78}};
    const GeoRect harbour{{32.7, -80.0}, {32.9, -79.8}};
    StubFrames()["cadrg"] = {Frame("gnc", wide, "GNC", 5e6), Frame("onc", wide, "ONC", 1e6)};
    StubFrames()["enc"] = {Frame("c", wide, "Coastal", 80000), Frame("h", harbour, "Harbour", 20000)};
    for (const char* key : {"cadrg", "enc"}) {
      fv::FormatFactories f;
      f.format_key = key;
      const std::string k = key;
      f.make_enumerator = [k] { return std::make_shared<StubEnumerator>(k); };
      ASSERT_TRUE(fv::RegisterFormat(f).ok());
    }
  }
  void TearDown() override { fv::ClearFormatRegistryForTest(); }

  /// Adds and scans one stub source; returns its id.
  int64_t AddSource(fv::Catalog& cat, const char* format) {
    int64_t src = 0;
    int added = 0;
    EXPECT_TRUE(cat.AddDataSource(std::string("/stub/") + format, format, 0, &src).ok());
    EXPECT_TRUE(cat.Scan(src, &added).ok());
    return src;
  }
};

std::vector<std::string> Ids(const std::vector<MenuItem>& items) {
  std::vector<std::string> out;
  for (const MenuItem& m : items)
    if (!m.command_id.empty()) out.push_back(m.command_id);
  return out;
}

std::vector<std::string> GroupItems(const fv::desk::Desk& desk) {
  std::vector<std::string> out;
  for (const std::string& id : Ids(desk.menus().Find("map")->items))
    if (id.compare(0, 10, "map.group.") == 0) out.push_back(id);
  return out;
}

TEST_F(DeskTest, TheMagnifierIsATool) {
  FakeDesk fd;
  const fv::desk::Desk& desk = fd.desk();
  const std::vector<std::string> tools = Ids(desk.menus().Find("tools")->items);
  const std::vector<std::string> map = Ids(desk.menus().Find("map")->items);
  EXPECT_NE(std::find(tools.begin(), tools.end(), "map.magnifier"), tools.end());
  EXPECT_EQ(std::find(map.begin(), map.end(), "map.magnifier"), map.end());
}

// MARK: Map groups follow the data

TEST_F(DeskTest, FamiliesAppearOnlyWithData) {
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  EXPECT_TRUE(GroupItems(desk).empty());
  EXPECT_EQ(desk.CurrentGroup(), nullptr);
  EXPECT_EQ(desk.CurrentStatus().message, "No map data in the catalog");
  EXPECT_FALSE(desk.commands().IsEnabled("map.recenter"));

  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(":memory:").ok());
  AddSource(*cat, "enc");
  AddSource(*cat, "cadrg");
  desk.SetCatalog(cat);
  // Table order, not scan order; nothing for elevation, OSM or DNC.
  EXPECT_EQ(GroupItems(desk), (std::vector<std::string>{"map.group.raster", "map.group.enc"}));
  ASSERT_NE(desk.CurrentGroup(), nullptr);
  EXPECT_EQ(desk.CurrentGroup()->id, "raster");
  EXPECT_TRUE(desk.commands().IsChecked("map.group.raster"));
  EXPECT_FALSE(desk.commands().IsChecked("map.group.enc"));
  EXPECT_EQ(desk.SelectGroup("dnc").code, fv::kUnsupported);
  EXPECT_EQ(desk.SelectGroup("nitf").code, fv::kNotFound);
}

TEST_F(DeskTest, MenuModelRebuildsOnACatalogChange) {
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(":memory:").ok());
  AddSource(*cat, "cadrg");
  desk.SetCatalog(cat);
  EXPECT_EQ(GroupItems(desk), (std::vector<std::string>{"map.group.raster"}));

  const int before = fd.shell().menus_changed;
  const uint64_t gen = desk.menus().Generation();
  const int64_t enc = AddSource(*cat, "enc");
  desk.CatalogChanged();
  EXPECT_GT(fd.shell().menus_changed, before);
  EXPECT_GT(desk.menus().Generation(), gen);
  EXPECT_EQ(GroupItems(desk), (std::vector<std::string>{"map.group.raster", "map.group.enc"}));

  ASSERT_TRUE(desk.Execute("map.group.enc").ok());
  EXPECT_EQ(desk.CurrentGroup()->id, "enc");
  // The ENC series survive their source's removal; the group must not.
  ASSERT_TRUE(cat->RemoveDataSource(enc).ok());
  desk.CatalogChanged();
  EXPECT_EQ(GroupItems(desk), (std::vector<std::string>{"map.group.raster"}));
  EXPECT_EQ(desk.CurrentGroup()->id, "raster");

  // A change that alters no menu is not signalled.
  const int settled = fd.shell().menus_changed;
  desk.CatalogChanged();
  EXPECT_EQ(fd.shell().menus_changed, settled);
}

TEST_F(DeskTest, GroupChoosesTheProductUnderTheView) {
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(":memory:").ok());
  AddSource(*cat, "enc");
  auto& mv = desk.map_view();
  mv.SetViewport(mv.View().WithCamera(GeoPoint{32.8, -79.9}, 20000, 0));
  desk.SetCatalog(cat);
  ASSERT_EQ(desk.CurrentGroup()->id, "enc");
  ASSERT_TRUE(mv.HasProduct());
  EXPECT_EQ(mv.Product().series_key, "Harbour");
  EXPECT_EQ(desk.CurrentStatus().product, "enc Harbour");
  EXPECT_EQ(desk.CurrentStatus().scale, "1:20,000");

  ASSERT_TRUE(desk.Execute("map.zoom_out").ok());
  ASSERT_TRUE(desk.Execute("map.zoom_out").ok());
  EXPECT_EQ(mv.Product().series_key, "Coastal");
}

// DTED levels and DNC libraries are catalogued at scale 0; the group's
// nominal scales put them on the ladder.
TEST_F(DeskTest, ElevationStepsFromDted1ToDted2) {
  const GeoRect wide{{30, -82}, {34, -78}};
  const GeoRect cell{{32, -80}, {33, -79}};
  StubFrames()["dted"] = {Frame("e1", wide, "DTED1", 0), Frame("e2", cell, "DTED2", 0)};
  StubFrames()["dted-shaded"] = StubFrames()["dted"];
  for (const char* key : {"dted", "dted-shaded"})
    ASSERT_TRUE(fv::desk::test::RegisterStubFormat(key).ok());

  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(":memory:").ok());
  AddSource(*cat, "dted");
  AddSource(*cat, "dted-shaded");
  auto& mv = desk.map_view();
  mv.SetViewport(mv.View().WithCamera(GeoPoint{32.78, -79.93}, 500e3, 0));
  desk.SetCatalog(cat);
  ASSERT_EQ(desk.CurrentGroup()->id, "elevation");
  ASSERT_TRUE(mv.HasProduct());
  EXPECT_EQ(mv.Product().format, "dted-shaded");
  EXPECT_EQ(mv.Product().series_key, "DTED1");
  EXPECT_EQ(desk.CurrentStatus().scale, "1:500,000");

  // 1:250k is nearer DTED2's 1:150k (×1.67) than DTED1's 1:500k (×2).
  ASSERT_TRUE(desk.Execute("map.zoom_in").ok());
  EXPECT_EQ(desk.CurrentStatus().scale, "1:250,000");
  EXPECT_EQ(mv.Product().format, "dted-shaded");
  EXPECT_EQ(mv.Product().series_key, "DTED2");

  // Nothing coarser than DTED1: zooming out magnifies it down.
  ASSERT_TRUE(desk.Execute("map.zoom_out").ok());
  ASSERT_TRUE(desk.Execute("map.zoom_out").ok());
  EXPECT_EQ(desk.CurrentStatus().scale, "1:1,000,000");
  EXPECT_EQ(mv.Product().series_key, "DTED1");
}

// Two clusters of DTED with nothing between them, as in testdata. Selecting
// Elevation keeps the view; Recenter lands on data, not the gap.
TEST_F(DeskTest, SelectingAGroupKeepsTheViewAndRecenterAvoidsGaps) {
  StubFrames()["dted-shaded"] = {Frame("east", GeoRect{{32, -81}, {33, -80}}, "DTED1", 0),
                                 Frame("west", GeoRect{{35, -106}, {36, -105}}, "DTED1", 0)};
  ASSERT_TRUE(fv::desk::test::RegisterStubFormat("dted-shaded").ok());

  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(":memory:").ok());
  AddSource(*cat, "cadrg");
  AddSource(*cat, "dted-shaded");
  desk.SetCatalog(cat);
  ASSERT_TRUE(desk.Execute("map.group.raster").ok());
  auto& mv = desk.map_view();
  desk.GoTo(GeoPoint{0, 0}, 1e7);

  ASSERT_TRUE(desk.Execute("map.group.elevation").ok());
  EXPECT_FALSE(mv.HasProduct());
  EXPECT_NEAR(mv.View().Center().lat, 0, 1e-9);
  EXPECT_NEAR(mv.View().Center().lon, 0, 1e-9);
  EXPECT_EQ(desk.CurrentStatus().message, "No Elevation map here");

  // The box centre (34, -93) is over nothing; the nearer cell's centre is used.
  ASSERT_TRUE(desk.Execute("map.recenter").ok());
  ASSERT_TRUE(mv.HasProduct());
  EXPECT_EQ(mv.Product().series_key, "DTED1");
  EXPECT_NEAR(mv.View().Center().lat, 32.5, 1e-9);
  EXPECT_NEAR(mv.View().Center().lon, -80.5, 1e-9);
  EXPECT_EQ(desk.CurrentStatus().message, "");
}

TEST_F(DeskTest, DncLibrariesTakeTheirTypeScale) {
  const GeoRect wide{{30, -82}, {34, -78}};
  const GeoRect harbour{{32.7, -80.0}, {32.9, -79.8}};
  StubFrames()["vpf"] = {Frame("g", wide, "gen17a", 0), Frame("c", wide, "coa17c", 0),
                         Frame("h", harbour, "h1707290", 0), Frame("b", wide, "browse", 0)};
  ASSERT_TRUE(fv::desk::test::RegisterStubFormat("vpf").ok());

  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(":memory:").ok());
  AddSource(*cat, "vpf");
  auto& mv = desk.map_view();
  mv.SetViewport(mv.View().WithCamera(GeoPoint{32.8, -79.9}, 300e3, 0));
  desk.SetCatalog(cat);
  ASSERT_EQ(desk.CurrentGroup()->id, "dnc");
  EXPECT_EQ(mv.Product().series_key, "coa17c");
  const fv::desk::MapGroup* dnc = desk.CurrentGroup();
  const auto at = fv::view::CatalogProductsAt(
      *cat, GeoPoint{32.8, -79.9}, dnc->formats,
      [dnc](const std::string& f, const std::string& k) { return dnc->NominalScaleOf(f, k); });
  std::vector<std::string> keys;
  for (const auto& p : at) keys.push_back(p.series_key);
  // Finest first; the browse library has no scale and stays off the ladder.
  EXPECT_EQ(keys, (std::vector<std::string>{"h1707290", "coa17c", "gen17a"}));
}

TEST(FormatScale, GroupsThousands) {
  EXPECT_EQ(fv::desk::FormatScale(50000), "1:50,000");
  EXPECT_EQ(fv::desk::FormatScale(999.6), "1:1,000");
  EXPECT_EQ(fv::desk::FormatScale(5e6), "1:5,000,000");
  EXPECT_EQ(fv::desk::FormatScale(0), "");
}

// MARK: Overlay commands

TEST_F(DeskTest, OverlayTypesBecomeCommands) {
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  const std::string grid = std::string("overlay.toggle.") + fv::app::kGridTypeId;
  const std::string points = std::string("overlay.new.") + fv::PointOverlay::kTypeId;
  ASSERT_NE(desk.commands().Find(grid), nullptr);
  ASSERT_NE(desk.commands().Find(points), nullptr);
  EXPECT_FALSE(desk.commands().IsChecked(grid));
  EXPECT_FALSE(desk.commands().IsEnabled("file.save"));

  ASSERT_TRUE(fd.Run({grid}).ok());
  EXPECT_TRUE(desk.commands().IsChecked(grid));
  // A static overlay is not a document: File ▸ Save stays off.
  EXPECT_FALSE(desk.commands().IsEnabled("file.save"));

  ASSERT_TRUE(fd.Run({points}).ok());
  EXPECT_TRUE(desk.commands().IsEnabled("file.save"));
  const auto instances = desk.commands().IdsWithPrefix("overlay.instance.");
  ASSERT_EQ(instances.size(), 1u);
  EXPECT_TRUE(desk.commands().IsChecked(instances[0]));
  EXPECT_NE(Ids(desk.menus().Find("overlay")->items).end(),
            std::find(Ids(desk.menus().Find("overlay")->items).begin(),
                      Ids(desk.menus().Find("overlay")->items).end(), instances[0]));

  fd.shell().next_save_answer = fv::app::AppShell::SaveAnswer::kDiscard;
  ASSERT_TRUE(fd.Run({"file.close"}).ok());
  EXPECT_TRUE(desk.commands().IdsWithPrefix("overlay.instance.").empty());
}

TEST_F(DeskTest, QuitStopsOnACancel) {
  FakeDesk fd;
  ASSERT_TRUE(fd.Run({std::string("overlay.new.") + fv::PointOverlay::kTypeId}).ok());
  fv::Overlay* doc = fd.desk().overlays().current();
  ASSERT_NE(doc, nullptr);
  ASSERT_NE(doc->AsPersistence(), nullptr);
  doc->AsPersistence()->set_dirty(true);
  fd.shell().next_save_answer = fv::app::AppShell::SaveAnswer::kCancel;
  ASSERT_TRUE(fd.Run({"app.quit"}).ok());
  EXPECT_EQ(fd.shell().quit_calls, 0);
  fd.shell().next_save_answer = fv::app::AppShell::SaveAnswer::kDiscard;
  ASSERT_TRUE(fd.Run({"app.quit"}).ok());
  EXPECT_EQ(fd.shell().quit_calls, 1);
}

// MARK: The editor menu

class ToolEditor : public fv::app::OverlayEditor {
 public:
  explicit ToolEditor(int* hits) : hits_(hits) {}
  fv::Status Activate() override { return fv::Status::Ok(); }
  fv::Status Deactivate() override { return fv::Status::Ok(); }
  bool AutoEnterOnCreate() const override { return false; }
  std::vector<fv::app::MenuNode> Tools() const override {
    fv::app::MenuNode draw;
    draw.label = "Draw";
    draw.icon = "pencil";
    draw.action = [this] { ++*hits_; };
    fv::app::MenuNode locked;
    locked.label = "Locked";
    locked.enabled = false;
    locked.action = [this] { *hits_ += 100; };
    fv::app::MenuNode sub;
    sub.label = "More";
    fv::app::MenuNode inner;
    inner.label = "Inner";
    inner.checked = true;
    inner.action = [] {};
    sub.children = {inner};
    return {draw, fv::app::MenuNode{}, locked, sub};
  }

 private:
  int* hits_;
};

TEST_F(DeskTest, TheEditorMenuExistsOnlyWhileEditing) {
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  int hits = 0;
  fv::app::OverlayTypeDesc d;
  d.id = "test.sketch";
  d.display_name = "Sketch";
  d.factory = [] { return std::make_shared<fv::Overlay>("sketch"); };
  d.editor_factory = [&hits] { return std::make_unique<ToolEditor>(&hits); };
  ASSERT_TRUE(desk.types().Register(std::move(d)).ok());
  desk.Refresh();
  EXPECT_EQ(desk.menus().Find("editor"), nullptr);

  ASSERT_TRUE(fd.Run({"editor.mode.test.sketch"}).ok());
  EXPECT_EQ(fd.shell().editor_mode, "test.sketch");
  const Menu* editor = desk.menus().Find("editor");
  ASSERT_NE(editor, nullptr);
  EXPECT_EQ(editor->title, "Sketch");
  ASSERT_EQ(editor->items.size(), 4u);
  EXPECT_EQ(editor->items[0].label, "Draw");
  EXPECT_EQ(editor->items[0].icon, "pencil");
  EXPECT_TRUE(editor->items[1].is_separator());
  EXPECT_EQ(editor->items[3].label, "More");
  ASSERT_EQ(editor->items[3].children.size(), 1u);
  EXPECT_TRUE(desk.commands().IsChecked(editor->items[3].children[0].command_id));
  EXPECT_TRUE(desk.commands().IsChecked("editor.mode.test.sketch"));

  ASSERT_TRUE(desk.Execute(editor->items[0].command_id).ok());
  EXPECT_EQ(hits, 1);
  EXPECT_EQ(desk.Execute(editor->items[2].command_id).code, fv::kUnsupported);
  EXPECT_EQ(hits, 1);

  ASSERT_TRUE(fd.Run({"editor.mode.test.sketch"}).ok());
  EXPECT_EQ(desk.menus().Find("editor"), nullptr);
  EXPECT_TRUE(desk.commands().IdsWithPrefix("editor.tool.").empty());
}

// MARK: Workspace

TEST_F(DeskTest, WorkspaceRoundTrips) {
  Scratch dir;
  const std::string catalog_path = dir.Path("catalog.sqlite");
  {
    fv::Catalog cat;
    ASSERT_TRUE(cat.Open(catalog_path).ok());
    AddSource(cat, "cadrg");
    AddSource(cat, "enc");
  }
  const std::string grid = std::string("overlay.toggle.") + fv::app::kGridTypeId;
  const std::string points_file = dir.Path("marks.fvpoints");

  FakeDesk a;
  auto& mv = a.desk().map_view();
  mv.SetViewport(mv.View().WithCamera(GeoPoint{32.8, -79.9}, 20000, 30));
  ASSERT_TRUE(a.desk().OpenCatalog(catalog_path).ok());
  ASSERT_TRUE(a.Run({"map.group.enc", "map.projection.mercator", grid,
                     std::string("overlay.new.") + fv::PointOverlay::kTypeId})
                  .ok());
  a.shell().save_spec = points_file;
  ASSERT_TRUE(a.Run({"file.save_as"}).ok());
  ASSERT_TRUE(a.shell().errors.empty()) << a.shell().errors[0].message;
  mv.SetViewport(mv.View().WithCamera(GeoPoint{32.81, -79.91}, 26000, 30));
  ASSERT_TRUE(mv.HasProduct());
  const std::string drawn = mv.Product().series_key;

  const std::string ws_path = dir.Path("charleston.fvws");
  a.shell().save_spec = ws_path;
  ASSERT_TRUE(a.Run({"file.save_workspace"}).ok());
  const Workspace saved = a.desk().CaptureWorkspace();
  EXPECT_EQ(saved.catalog_path, catalog_path);
  EXPECT_EQ(saved.map_group, "enc");
  EXPECT_EQ(saved.product_series_key, drawn);
  EXPECT_EQ(saved.projection, fv::ProjectionType::kMercator);
  EXPECT_EQ(saved.overlays.at("count"), "2");

  FakeDesk b;
  b.shell().files_to_open = {ws_path};
  ASSERT_TRUE(b.Run({"file.open_workspace"}).ok());
  EXPECT_TRUE(b.shell().errors.empty());
  EXPECT_TRUE(b.desk().warnings().empty()) << b.desk().warnings()[0];
  const Workspace restored = b.desk().CaptureWorkspace();
  EXPECT_EQ(restored, saved);
  EXPECT_EQ(b.desk().CurrentGroup()->id, "enc");
  EXPECT_TRUE(b.desk().commands().IsChecked(grid));
  EXPECT_TRUE(b.desk().commands().IsChecked("map.projection.mercator"));
  auto docs = b.desk().overlays().OfType(fv::PointOverlay::kTypeId);
  ASSERT_EQ(docs.size(), 1u);
  EXPECT_EQ(docs[0]->AsPersistence()->file_spec(), points_file);
}

TEST_F(DeskTest, AWorkspaceReopensAWebLayerThroughItsSourceWithItsStyle) {
  int opens = 0;
  fv::FeatureSourceDesc source;
  source.name = "desk-test";
  source.matches = [](const std::string& spec) { return spec.rfind("https://desk.test/", 0) == 0; };
  source.open = [&opens](const std::string&, fv::FeatureSourceResult* out) {
    ++opens;
    auto layer = std::make_shared<fv::MemoryFeatureLayer>("Gauges", fv::FeatureSchema());
    fv::Feature f;
    f.geometry = fv::Geometry::Point(GeoPoint{32.8, -79.9});
    layer->Insert(&f);
    out->layer = layer;
    return fv::Status::Ok();
  };
  ASSERT_TRUE(fv::RegisterFeatureSource(source).ok());
  const std::string spec = "https://desk.test/ogcapi|layername=gauges";

  FakeDesk a;
  EXPECT_EQ(a.desk().session().OpenFile(fv::app::TypeId(), spec), FlowResult::kDone);
  auto opened = a.desk().overlays().OfType(fv::FeatureOverlay::kTypeId);
  ASSERT_EQ(opened.size(), 1u);
  auto* overlay = static_cast<fv::FeatureOverlay*>(opened[0].get());
  fv::FeatureStyle style = overlay->style();
  style.symbol.marker_size_px = 17;
  overlay->SetStyle(style);
  const Workspace saved = a.desk().CaptureWorkspace();
  EXPECT_EQ(saved.overlays.at("0.file"), spec);
  EXPECT_NE(saved.overlays.find("0.prop.style"), saved.overlays.end());

  FakeDesk b;
  EXPECT_EQ(b.desk().ApplyWorkspace(saved), FlowResult::kDone);
  EXPECT_TRUE(b.desk().warnings().empty()) << b.desk().warnings()[0];
  EXPECT_EQ(opens, 2);
  auto reopened = b.desk().overlays().OfType(fv::FeatureOverlay::kTypeId);
  ASSERT_EQ(reopened.size(), 1u);
  auto* restored = static_cast<fv::FeatureOverlay*>(reopened[0].get());
  EXPECT_EQ(restored->AsPersistence()->file_spec(), spec);
  EXPECT_TRUE(restored->from_source());
  EXPECT_EQ(restored->style().symbol.marker_size_px, 17);
  fv::UnregisterFeatureSource("desk-test");
}

TEST_F(DeskTest, WorkspaceRestoreIsBestEffort) {
  FakeDesk fd;
  Workspace w;
  w.catalog_path = "/no/such/catalog.sqlite";
  w.map_group = "dnc";
  w.overlays = {{"count", "1"}, {"0.type", "gone.plugin"}, {"0.file", ""}, {"0.visible", "true"}};
  EXPECT_EQ(fd.desk().ApplyWorkspace(w), FlowResult::kDone);
  EXPECT_GE(fd.desk().warnings().size(), 3u);
  EXPECT_TRUE(fd.desk().overlays().Overlays().empty());
}

TEST_F(DeskTest, ACancelledCloseStopsTheRestore) {
  FakeDesk fd;
  ASSERT_TRUE(fd.Run({std::string("overlay.new.") + fv::PointOverlay::kTypeId}).ok());
  fd.desk().overlays().current()->AsPersistence()->set_dirty(true);
  fd.shell().next_save_answer = fv::app::AppShell::SaveAnswer::kCancel;
  Workspace w;
  w.map_group = "raster";
  EXPECT_EQ(fd.desk().ApplyWorkspace(w), FlowResult::kCanceled);
  EXPECT_EQ(fd.desk().overlays().Overlays().size(), 1u);
}

// MARK: Rendering

TEST_F(DeskTest, RenderDrawsTheOverlayStack) {
  Scratch dir;
  FakeDesk fd(320, 240);
  auto& mv = fd.desk().map_view();
  mv.SetViewport(mv.View().WithCamera(GeoPoint{32.8, -79.9}, 2e6, 0));
  fv::PixelBuffer empty;
  ASSERT_TRUE(fd.Render(&empty).ok());
  ASSERT_TRUE(fd.Run({std::string("overlay.toggle.") + fv::app::kGridTypeId}).ok());
  fv::PixelBuffer with_grid;
  ASSERT_TRUE(fd.Render(&with_grid).ok());
  ASSERT_EQ(with_grid.Width(), 320);
  int changed = 0;
  for (int y = 0; y < with_grid.Height(); ++y)
    for (int x = 0; x < with_grid.Width() * 4; ++x)
      changed += with_grid.Row(y)[x] != empty.Row(y)[x];
  EXPECT_GT(changed, 0);
  const std::string png = dir.Path("grid.png");
  ASSERT_TRUE(fd.RenderPng(png).ok());
  EXPECT_GT(std::filesystem::file_size(png), 100u);
}

TEST(DeskData, RendersAGeoTiffBaseMap) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  const std::string dir = root ? std::string(root) + "/geotiff" : std::string();
  if (dir.empty() || !std::filesystem::exists(dir)) GTEST_SKIP() << "no testdata/geotiff";
  fv::ClearFormatRegistryForTest();
  fv::RegisterBuiltinFormats();
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(":memory:").ok());
  int64_t src = 0;
  int added = 0;
  ASSERT_TRUE(cat->AddDataSource(dir, "geotiff", 0, &src).ok());
  ASSERT_TRUE(cat->Scan(src, &added).ok());
  ASSERT_GT(added, 0);

  FakeDesk fd(256, 256);
  fd.desk().SetCatalog(cat);
  ASSERT_EQ(fd.desk().CurrentGroup()->id, "raster");
  ASSERT_TRUE(fd.Run({"map.recenter"}).ok());
  auto& mv = fd.desk().map_view();
  ASSERT_TRUE(mv.HasProduct());
  EXPECT_EQ(mv.Product().format, "geotiff");
  fv::PixelBuffer buf;
  ASSERT_TRUE(fd.Render(&buf).ok());
  int lit = 0;
  for (int y = 0; y < buf.Height(); ++y)
    for (int x = 0; x < buf.Width(); ++x) {
      const unsigned char* p = buf.Row(y) + 4 * x;
      lit += (p[0] | p[1] | p[2]) != 0;
    }
  EXPECT_GT(lit, buf.Width() * buf.Height() / 4);
  fv::ClearFormatRegistryForTest();
}

// MARK: Elevation overlays

TEST_F(DeskTest, ElevationOverlaysWithoutDtedSayWhy) {
  FakeDesk fd(64, 64);
  const std::string id = fv::ContourOverlay::kTypeId;
  ASSERT_TRUE(fd.Run({"overlay.toggle." + id}).ok());
  ASSERT_NE(fd.desk().overlays().FirstOfType(id), nullptr);
  ASSERT_EQ(fd.shell().errors.size(), 1u);
  EXPECT_NE(fd.shell().errors[0].message.find("Contour Lines"), std::string::npos);
  EXPECT_EQ(fd.desk().elevation_source(), nullptr);
}

TEST(DeskData, ElevationOverlaysDrawFromTheCatalogsDted) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  const std::string dir = root ? std::string(root) + "/dted" : std::string();
  if (dir.empty() || !std::filesystem::exists(dir)) GTEST_SKIP() << "no testdata/dted";
  fv::ClearFormatRegistryForTest();
  fv::RegisterBuiltinFormats();
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(":memory:").ok());
  int64_t src = 0;
  int added = 0;
  // Catalogued twice, as Generate Coverage does: elevation and shaded relief.
  for (const char* format : {"dted", "dted-shaded"}) {
    ASSERT_TRUE(cat->AddDataSource(dir, format, 0, &src).ok());
    ASSERT_TRUE(cat->Scan(src, &added).ok());
  }

  FakeDesk fd(256, 256);
  auto& mv = fd.desk().map_view();
  // Inside W084/n34, a cell the shipped sample set also carries.
  mv.SetViewport(mv.View().WithCamera(GeoPoint{34.5, -83.5}, 250000, 0));
  // Turned on before the catalog: the catalog change hands it the source.
  const std::string contour_id = fv::ContourOverlay::kTypeId;
  ASSERT_TRUE(fd.Run({"overlay.toggle." + contour_id}).ok());
  fd.desk().SetCatalog(cat);
  ASSERT_NE(fd.desk().elevation_source(), nullptr);
  const size_t errors = fd.shell().errors.size();
  const std::string mask_id = fv::TAMaskOverlay::kTypeId;
  ASSERT_TRUE(fd.Run({"overlay.toggle." + mask_id}).ok());
  EXPECT_EQ(fd.shell().errors.size(), errors);

  fv::PixelBuffer buf;
  const fv::Status drawn = fd.Render(&buf);
  ASSERT_TRUE(drawn.ok()) << drawn.message;
  auto contour = std::dynamic_pointer_cast<fv::ContourOverlay>(
      fd.desk().overlays().FirstOfType(contour_id));
  auto mask = std::dynamic_pointer_cast<fv::TAMaskOverlay>(
      fd.desk().overlays().FirstOfType(mask_id));
  ASSERT_TRUE(contour && mask);
  EXPECT_FALSE(contour->last_draw().no_source);
  EXPECT_GT(contour->last_draw().lines_drawn, 0);
  EXPECT_FALSE(mask->last_draw().no_source);
  int banded = 0;
  for (int n : mask->last_draw().band_pixels) banded += n;
  EXPECT_GT(banded, 0);
  fv::ClearFormatRegistryForTest();
}

TEST(DeskData, ContoursDrawFromALidarFolderOverNoDted) {
  Scratch dir;
  const std::string root = dir.Path("data");
  std::filesystem::create_directories(root + "/lidar");
  fv::test_dem::DemSpec dem;  // 0.0001 deg posts, rising 0.5 m per post to the east
  dem.width = dem.height = 200;
  dem.scale = {0.0001, 0.0001, 0.0};
  dem.tiepoint = {0, 0, 0, -80.01, 32.61, 0};
  dem.value = [](int c, int) { return 10.0 + 0.5 * c; };
  fv::test_dem::WriteDem(root + "/lidar/slope.tif", dem);

  fv::ClearFormatRegistryForTest();
  fv::RegisterBuiltinFormats();
  const std::string catalog_path = dir.Path("catalog.sqlite");
  {
    fv::desk::CatalogBuild build(catalog_path, fv::desk::PlanScan(root));
    build.Wait();
    bool lidar = false;
    for (const auto& r : build.Results())
      lidar = lidar || (r.format == "lidar" && std::filesystem::path(r.path).filename() == "lidar");
    EXPECT_TRUE(lidar) << build.Summary();
  }
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(catalog_path).ok());

  FakeDesk fd(256, 256);
  auto& mv = fd.desk().map_view();
  mv.SetViewport(mv.View().WithCamera(GeoPoint{32.6, -80.0}, 20000, 0));
  const std::string contour_id = fv::ContourOverlay::kTypeId;
  ASSERT_TRUE(fd.Run({"overlay.toggle." + contour_id}).ok());
  fd.desk().SetCatalog(cat);
  ASSERT_NE(fd.desk().elevation_source(), nullptr);
  double feet = 0;
  ASSERT_TRUE(fd.desk().ElevationFeetAt(GeoPoint{32.6, -80.0}, &feet));
  // Post c = 99.5 at lon -80.0: 59.75 m.
  EXPECT_NEAR(feet, 59.75 / 0.3048, 0.5);

  fv::PixelBuffer buf;
  const fv::Status drawn = fd.Render(&buf);
  ASSERT_TRUE(drawn.ok()) << drawn.message;
  auto contour = std::dynamic_pointer_cast<fv::ContourOverlay>(
      fd.desk().overlays().FirstOfType(contour_id));
  ASSERT_TRUE(contour);
  EXPECT_FALSE(contour->last_draw().no_source);
  EXPECT_GT(contour->last_draw().lines_drawn, 0);
  fv::ClearFormatRegistryForTest();
}

TEST(DeskData, ElevationMapsReachLidarAndItsOverlaysUseIt) {
  Scratch dir;
  const std::string root = dir.Path("data");
  std::filesystem::create_directories(root + "/lidar");
  fv::test_dem::DemSpec dem;  // 0.0001 deg posts over rolling ground
  dem.width = dem.height = 200;
  dem.scale = {0.0001, 0.0001, 0.0};
  dem.tiepoint = {0, 0, 0, -80.01, 32.61, 0};
  dem.value = [](int c, int r) { return 40.0 + 15 * std::sin(c * 0.1) + 10 * std::cos(r * 0.07); };
  fv::test_dem::WriteDem(root + "/lidar/hills.tif", dem);

  fv::ClearFormatRegistryForTest();
  fv::RegisterBuiltinFormats();
  const std::string catalog_path = dir.Path("catalog.sqlite");
  {
    fv::desk::CatalogBuild build(catalog_path, fv::desk::PlanScan(root));
    build.Wait();
  }
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(catalog_path).ok());

  FakeDesk fd(256, 256);
  fd.desk().SetCatalog(cat);
  ASSERT_TRUE(fd.desk().SelectGroup("elevation").ok());
  fd.desk().GoTo(GeoPoint{32.6, -80.0}, 20000);
  ASSERT_TRUE(fd.desk().map_view().HasProduct());
  EXPECT_EQ(fd.desk().map_view().Product().format, "lidar-shaded");

  const std::string contour_id = fv::ContourOverlay::kTypeId;
  const std::string mask_id = fv::TAMaskOverlay::kTypeId;
  ASSERT_TRUE(fd.Run({"overlay.toggle." + contour_id}).ok());
  ASSERT_TRUE(fd.Run({"overlay.toggle." + mask_id}).ok());
  fv::PixelBuffer buf;
  const fv::Status drawn = fd.Render(&buf);
  ASSERT_TRUE(drawn.ok()) << drawn.message;
  EXPECT_EQ(buf.Row(10)[4 * 10 + 3], 255) << "no shaded relief under the overlays";
  auto contour = std::dynamic_pointer_cast<fv::ContourOverlay>(
      fd.desk().overlays().FirstOfType(contour_id));
  auto mask = std::dynamic_pointer_cast<fv::TAMaskOverlay>(
      fd.desk().overlays().FirstOfType(mask_id));
  ASSERT_TRUE(contour && mask);
  EXPECT_FALSE(contour->last_draw().no_source);
  EXPECT_GT(contour->last_draw().lines_drawn, 0);
  EXPECT_FALSE(mask->last_draw().no_source);
  fv::ClearFormatRegistryForTest();
}

// MARK: Points

TEST_F(DeskTest, PointEditorAddsAPointWhereClicked) {
  FakeDesk fd(400, 300);
  fv::desk::Desk& desk = fd.desk();
  auto& mv = desk.map_view();
  mv.SetViewport(mv.View().WithCamera(GeoPoint{32.6, -80.0}, 50000, 0));

  ASSERT_TRUE(fd.Run({std::string("editor.mode.") + fv::PointOverlay::kTypeId}).ok());
  ASSERT_TRUE(desk.Editing());
  auto points = std::dynamic_pointer_cast<fv::PointOverlay>(
      desk.overlays().FirstOfType(fv::PointOverlay::kTypeId));
  ASSERT_NE(points, nullptr);
  EXPECT_NE(points->host(), nullptr);
  const Menu* editor = desk.menus().Find("editor");
  ASSERT_NE(editor, nullptr);
  EXPECT_EQ(editor->title, "Points");
  std::map<std::string, std::string> by_icon;
  for (const MenuItem& item : editor->items)
    if (!item.is_separator()) by_icon[item.icon] = item.command_id;
  for (const char* icon : {"add_point", "delete_point", "labels", "undo", "redo"})
    ASSERT_EQ(by_icon.count(icon), 1u) << icon;
  EXPECT_FALSE(desk.commands().IsEnabled(by_icon["delete_point"]));
  EXPECT_FALSE(desk.commands().IsEnabled(by_icon["undo"]));

  fv::PixelBuffer buf;
  ASSERT_TRUE(fd.Render(&buf).ok());  // a point set picks with the last projection
  ASSERT_TRUE(desk.Execute(by_icon["add_point"]).ok());
  EXPECT_TRUE(desk.commands().IsChecked(by_icon["add_point"]));
  ASSERT_TRUE(desk.OverlayPointerDown(200, 150));
  desk.OverlayPointerUp(200, 150);
  ASSERT_EQ(points->points().size(), 1u);
  EXPECT_NEAR(points->points()[0].position.lat, 32.6, 1e-3);
  EXPECT_NEAR(points->points()[0].position.lon, -80.0, 1e-3);
  // A point's add mode is spent by the click (route's stays armed).
  EXPECT_FALSE(desk.commands().IsChecked(by_icon["add_point"]));
  EXPECT_TRUE(desk.commands().IsEnabled(by_icon["delete_point"]));

  ASSERT_TRUE(desk.Execute(by_icon["labels"]).ok());
  EXPECT_TRUE(points->show_labels());
  EXPECT_TRUE(desk.commands().IsChecked(by_icon["labels"]));

  ASSERT_TRUE(desk.Execute(by_icon["delete_point"]).ok());
  EXPECT_TRUE(points->points().empty());
  ASSERT_TRUE(desk.Execute(by_icon["undo"]).ok());
  EXPECT_EQ(points->points().size(), 1u);
  ASSERT_TRUE(desk.Execute(by_icon["redo"]).ok());
  EXPECT_TRUE(points->points().empty());
}

// MARK: Routes

TEST_F(DeskTest, RouteEditorAddsWaypointsWhereClicked) {
  FakeDesk fd(400, 300);
  fv::desk::Desk& desk = fd.desk();
  auto& mv = desk.map_view();
  mv.SetViewport(mv.View().WithCamera(GeoPoint{32.6, -80.0}, 50000, 0));
  // Without an editor the stack sees no pointer events, so the map pans.
  EXPECT_FALSE(desk.OverlayPointerDown(200, 150));

  ASSERT_TRUE(fd.Run({std::string("editor.mode.") + fv::RouteOverlay::kTypeId}).ok());
  ASSERT_TRUE(desk.Editing());
  auto route = std::dynamic_pointer_cast<fv::RouteOverlay>(
      desk.overlays().FirstOfType(fv::RouteOverlay::kTypeId));
  ASSERT_NE(route, nullptr);
  EXPECT_NE(route->host(), nullptr);
  ASSERT_NE(desk.menus().Find("editor"), nullptr);

  fv::PixelBuffer buf;
  ASSERT_TRUE(fd.Render(&buf).ok());  // a route picks with the last projection
  fv::KeyEvent a;
  a.key = 'A';
  ASSERT_TRUE(desk.OverlayKeyDown(a));
  ASSERT_TRUE(desk.OverlayPointerDown(200, 150));
  desk.OverlayPointerUp(200, 150);
  // Add mode stays armed for the second click.
  ASSERT_TRUE(desk.OverlayPointerDown(300, 100));
  desk.OverlayPointerUp(300, 100);
  ASSERT_EQ(route->waypoints().size(), 2u);
  EXPECT_NEAR(route->waypoints()[0].position.lat, 32.6, 1e-3);
  EXPECT_NEAR(route->waypoints()[0].position.lon, -80.0, 1e-3);
  EXPECT_GT(route->waypoints()[1].position.lat, 32.6);
  EXPECT_GT(route->waypoints()[1].position.lon, -80.0);

  // While Add is armed the status bar says what a click does.
  ASSERT_TRUE(fd.Render(&buf).ok());
  desk.OverlayHover(200, 150);
  EXPECT_EQ(desk.CurrentStatus().feedback, "Add waypoint");
  fv::KeyEvent escape;
  escape.key = fv::Key::kEscape;
  ASSERT_TRUE(desk.OverlayKeyDown(escape));

  // Hovering a waypoint puts its hint in the status bar; open map clears it.
  desk.OverlayHover(200, 150);
  const std::string label = route->waypoints()[0].label;
  EXPECT_NE(desk.CurrentStatus().feedback.find("waypoint " + label), std::string::npos)
      << desk.CurrentStatus().feedback;
  desk.OverlayHover(20, 280);
  EXPECT_EQ(desk.CurrentStatus().feedback, "");
  desk.OverlayHover(200, 150);
  desk.OverlayHoverExit();
  EXPECT_EQ(desk.CurrentStatus().feedback, "");
}

/// A core overlay takes its services from the host: a feature overlay joining
/// the stack gets the window's undo stack and display scale, and a change of
/// display scale reaches it by rebinding.
TEST_F(DeskTest, FeatureOverlayTakesItsServicesFromTheHost) {
  FakeDesk fd(400, 300);
  fv::desk::Desk& desk = fd.desk();
  auto feature = std::make_shared<fv::FeatureOverlay>();
  ASSERT_TRUE(desk.overlays().Add(feature).ok());
  ASSERT_NE(feature->host(), nullptr);
  EXPECT_EQ(feature->display_scale(), desk.map_view().View().DisplayScale());

  desk.map_view().Resize(400, 300, 2.0, 0.3528);
  desk.DisplayScaleChanged();
  EXPECT_EQ(feature->display_scale(), 2.0);

  ASSERT_TRUE(desk.overlays().Remove(feature).ok());
  EXPECT_EQ(feature->host(), nullptr);
}

TEST_F(DeskTest, EditUndoUndoesAWaypointDrag) {
  FakeDesk fd(400, 300);
  fv::desk::Desk& desk = fd.desk();
  auto& mv = desk.map_view();
  mv.SetViewport(mv.View().WithCamera(GeoPoint{32.6, -80.0}, 50000, 0));
  ASSERT_TRUE(fd.Run({std::string("editor.mode.") + fv::RouteOverlay::kTypeId}).ok());
  auto route = std::dynamic_pointer_cast<fv::RouteOverlay>(
      desk.overlays().FirstOfType(fv::RouteOverlay::kTypeId));
  ASSERT_NE(route, nullptr);
  fv::PixelBuffer buf;
  ASSERT_TRUE(fd.Render(&buf).ok());
  fv::KeyEvent a;
  a.key = 'A';
  ASSERT_TRUE(desk.OverlayKeyDown(a));
  for (double x : {200.0, 300.0}) {
    ASSERT_TRUE(desk.OverlayPointerDown(x, 150));
    desk.OverlayPointerUp(x, 150);
  }
  fv::KeyEvent escape;
  escape.key = fv::Key::kEscape;
  ASSERT_TRUE(desk.OverlayKeyDown(escape));
  ASSERT_EQ(route->waypoints().size(), 2u);
  const GeoPoint placed = route->waypoints()[0].position;

  ASSERT_TRUE(fd.Render(&buf).ok());
  ASSERT_TRUE(desk.OverlayPointerDown(200, 150));
  desk.OverlayPointerDrag(220, 180);
  desk.OverlayPointerDrag(240, 200);
  desk.OverlayPointerUp(240, 200);
  const GeoPoint dragged = route->waypoints()[0].position;
  ASSERT_LT(dragged.lat, placed.lat);
  EXPECT_FALSE(desk.undo().CanUndo());  // routes keep their own history

  ASSERT_TRUE(desk.commands().IsEnabled("edit.undo"));
  const int invalidates = fd.shell().invalidate_calls;
  ASSERT_TRUE(fd.Run({"edit.undo"}).ok());
  EXPECT_GT(fd.shell().invalidate_calls, invalidates);
  EXPECT_DOUBLE_EQ(route->waypoints()[0].position.lat, placed.lat);
  EXPECT_DOUBLE_EQ(route->waypoints()[0].position.lon, placed.lon);
  ASSERT_TRUE(fd.Run({"edit.redo"}).ok());
  EXPECT_DOUBLE_EQ(route->waypoints()[0].position.lat, dragged.lat);
  EXPECT_DOUBLE_EQ(route->waypoints()[0].position.lon, dragged.lon);

  // A workspace edit on the Desk stack comes first.
  int undone = 0;
  desk.undo().Push(fv::app::UndoEntry{"Nudge", nullptr,
                                      [&undone] { ++undone; return fv::Status::Ok(); },
                                      [] { return fv::Status::Ok(); }});
  ASSERT_TRUE(fd.Run({"edit.undo"}).ok());
  EXPECT_EQ(undone, 1);
  EXPECT_DOUBLE_EQ(route->waypoints()[0].position.lat, dragged.lat);
  EXPECT_DOUBLE_EQ(route->waypoints()[0].position.lon, dragged.lon);
}

TEST_F(DeskTest, RoutesShareThePlannerFromTheSettings) {
  FakeDesk fd(64, 64);
  EXPECT_EQ(fd.desk().route_planner(), nullptr);
  ASSERT_TRUE(fd.Run({std::string("overlay.new.") + fv::RouteOverlay::kTypeId}).ok());
  auto route = std::dynamic_pointer_cast<fv::RouteOverlay>(
      fd.desk().overlays().FirstOfType(fv::RouteOverlay::kTypeId));
  ASSERT_NE(route, nullptr);
  EXPECT_EQ(route->planner(), nullptr);
  fd.settings().Set("routing.graph", "/nonexistent/kiawah.fvroad");
  fd.desk().SettingsLoaded();
  ASSERT_NE(fd.desk().route_planner(), nullptr);
  EXPECT_EQ(route->planner(), fd.desk().route_planner());
}

TEST_F(DeskTest, ANewRouteTakesTheConfiguredProfile) {
  FakeDesk fd(64, 64);
  fd.settings().Set("routing.profile", "bicycle");
  fd.desk().SettingsLoaded();
  ASSERT_TRUE(fd.Run({std::string("overlay.new.") + fv::RouteOverlay::kTypeId}).ok());
  auto route = std::dynamic_pointer_cast<fv::RouteOverlay>(
      fd.desk().overlays().FirstOfType(fv::RouteOverlay::kTypeId));
  ASSERT_NE(route, nullptr);
  EXPECT_EQ("bicycle", route->profile());
  EXPECT_FALSE(route->is_dirty());
}

// MARK: Reachability and shortcuts

/// Every command id in `items` and their submenus.
void CollectIds(const std::vector<MenuItem>& items, std::set<std::string>* out) {
  for (const MenuItem& m : items) {
    if (!m.command_id.empty()) out->insert(m.command_id);
    CollectIds(m.children, out);
  }
}

TEST_F(DeskTest, EveryCommandIsReachableFromTheMenusToolbarOrLayerMenus) {
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(":memory:").ok());
  AddSource(*cat, "cadrg");
  AddSource(*cat, "enc");
  desk.SetCatalog(cat);
  int hits = 0;
  fv::app::OverlayTypeDesc d;
  d.id = "test.sketch";
  d.display_name = "Sketch";
  d.factory = [] { return std::make_shared<fv::Overlay>("sketch"); };
  d.editor_factory = [&hits] { return std::make_unique<ToolEditor>(&hits); };
  ASSERT_TRUE(desk.types().Register(std::move(d)).ok());
  desk.Refresh();
  // A file overlay open and an editor active, so their commands exist too.
  const std::vector<std::string> news = desk.commands().IdsWithPrefix("overlay.new.");
  ASSERT_FALSE(news.empty());
  ASSERT_TRUE(fd.Run({news.front(), "editor.mode.test.sketch"}).ok());
  ASSERT_FALSE(desk.commands().IdsWithPrefix("overlay.instance.").empty());
  ASSERT_FALSE(desk.commands().IdsWithPrefix("editor.tool.").empty());

  std::set<std::string> reachable;
  for (const Menu& m : desk.menus().Menus()) CollectIds(m.items, &reachable);
  CollectIds(desk.menus().Toolbar(), &reachable);
  CollectIds(desk.LayerMenu(), &reachable);
  CollectIds(desk.SourceMenu(), &reachable);
  CollectIds(desk.RuleMenu(), &reachable);
  // The feature editor's palette runs these through its own editor.tool ids.
  for (const char* id : {"overlay.attribute_table", "overlay.edit_feature", "overlay.style",
                         "overlay.style_feature", "overlay.fields"})
    reachable.insert(id);
  // An alias of Overlay ▸ New ▸ Feature Layer… that PeregrineGtk runs by id.
  reachable.insert("overlay.new_layer");
  // Buttons on the Map ▸ Options pages.
  for (const fv::desk::MapOptionsSource& src : fv::desk::BuiltinMapOptions())
    for (const fv::desk::OptionsAction& a : src.actions) reachable.insert(a.command);
  for (const std::string& id : desk.commands().Ids())
    EXPECT_TRUE(reachable.count(id)) << id << " is in no menu and not on the toolbar";
}

TEST_F(DeskTest, TheToolbarShowsOnlyCommandsWithIcons) {
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  int hits = 0;
  fv::app::OverlayTypeDesc d;
  d.id = "test.sketch";
  d.display_name = "Sketch";
  d.icon = "sketch";
  d.factory = [] { return std::make_shared<fv::Overlay>("sketch"); };
  d.editor_factory = [&hits] { return std::make_unique<ToolEditor>(&hits); };
  ASSERT_TRUE(desk.types().Register(std::move(d)).ok());
  desk.Refresh();
  EXPECT_EQ(Ids(desk.menus().Toolbar()),
            (std::vector<std::string>{"overlay.layers_panel", "map.magnifier", "editor.mode.fv.points",
                                      "editor.mode.fv.features", "editor.mode.fv.movingmap",
                                      "editor.mode.fv.route", "editor.mode.test.sketch"}));

  // While editing, the tools with icons follow; "Locked" and "More ▸ Inner"
  // have none and stay in the Sketch menu.
  ASSERT_TRUE(fd.Run({"editor.mode.test.sketch"}).ok());
  const std::vector<MenuItem>& bar = desk.menus().Toolbar();
  ASSERT_FALSE(bar.empty());
  EXPECT_EQ(bar.back().label, "Draw");
  EXPECT_EQ(bar.back().icon, "pencil");
  EXPECT_TRUE(bar[bar.size() - 2].is_separator());
  for (const MenuItem& m : bar) EXPECT_TRUE(m.is_separator() || !m.icon.empty()) << m.label;
}

TEST_F(DeskTest, ShortcutsFollowThePlatformConventions) {
  FakeDesk fd;
  const fv::desk::CommandRegistry& c = fd.desk().commands();
  EXPECT_TRUE(c.warnings().empty()) << c.warnings().front();
  auto bound = [&c](const char* text) -> std::string {
    fv::desk::Shortcut s;
    EXPECT_TRUE(fv::desk::Shortcut::Parse(text, &s)) << text;
    const fv::desk::Command* cmd = c.FindByShortcut(s);
    return cmd ? cmd->id : std::string();
  };
  EXPECT_EQ(bound("Primary+S"), "file.save");
  EXPECT_EQ(bound("Primary+Shift+S"), "file.save_as");
  EXPECT_EQ(bound("Primary+W"), "file.close");
  EXPECT_EQ(bound("Primary+Shift+O"), "overlay.open");
  for (const char* arrow : {"Up", "Down", "Left", "Right"})
    EXPECT_EQ(bound(arrow).rfind("map.pan.", 0), 0u) << arrow;
  EXPECT_EQ(bound("Primary+Q"), "app.quit");
  EXPECT_EQ(bound("Primary+="), "map.zoom_in");
  EXPECT_EQ(bound("Primary+-"), "map.zoom_out");
  EXPECT_EQ(bound("Primary+Alt+O"), "map.catalog_open");
  EXPECT_EQ(bound("Alt+Left"), "map.rotate.left");
  EXPECT_EQ(bound("Alt+Right"), "map.rotate.right");
  EXPECT_EQ(bound("Primary+Shift+Up"), "map.rotate.north");
  EXPECT_EQ(bound("Primary+]"), "view.symbols_larger");
  EXPECT_EQ(bound("Primary+["), "view.symbols_smaller");
  EXPECT_EQ(bound("Primary+0"), "view.symbols_actual");
  // Held by the system or the app menu on macOS (hide, hide others,
  // minimise, settings, cycle windows) or by the map widget (Page Up/Down).
  for (const char* reserved :
       {"Primary+H", "Primary+Alt+H", "Primary+M", "Primary+,", "Primary+`", "PageUp", "PageDown"})
    EXPECT_EQ(bound(reserved), "") << reserved;
}

TEST_F(DeskTest, CmdRAndCmdOChooseRasterAndOpenStreetMap) {
  StubFrames()["osm"] = {Frame("kiawah", GeoRect{{32.5, -80.2}, {32.7, -80.0}}, "kiawah", 0)};
  fv::FormatFactories f;
  f.format_key = "osm";
  f.make_enumerator = [] { return std::make_shared<StubEnumerator>("osm"); };
  ASSERT_TRUE(fv::RegisterFormat(f).ok());
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  auto cat = std::make_shared<fv::Catalog>();
  ASSERT_TRUE(cat->Open(":memory:").ok());
  AddSource(*cat, "cadrg");
  AddSource(*cat, "osm");
  desk.SetCatalog(cat);
  fv::desk::Shortcut r, o;
  ASSERT_TRUE(fv::desk::Shortcut::Parse("Primary+R", &r));
  ASSERT_TRUE(fv::desk::Shortcut::Parse("Primary+O", &o));
  ASSERT_NE(desk.commands().FindByShortcut(r), nullptr);
  ASSERT_NE(desk.commands().FindByShortcut(o), nullptr);
  EXPECT_EQ(desk.commands().FindByShortcut(r)->id, "map.group.raster");
  EXPECT_EQ(desk.commands().FindByShortcut(o)->id, "map.group.osm");
  EXPECT_TRUE(desk.commands().warnings().empty()) << desk.commands().warnings().front();
}

TEST_F(DeskTest, AnArrowPansHalfAScreen) {
  FakeDesk fd(200, 100);
  fv::desk::Desk& desk = fd.desk();
  desk.GoTo(GeoPoint{0, 0}, 1e6);
  const fv::view::Viewport v = desk.map_view().View();
  const fv::view::PointF c = v.SurfaceCenter();
  const GeoPoint east_edge = v.GeoAt(fv::view::PointF{c.x + v.WidthPt() / 2, c.y});
  const GeoPoint north_edge = v.GeoAt(fv::view::PointF{c.x, c.y - v.HeightPt() / 2});

  ASSERT_TRUE(desk.Execute("map.pan.east").ok());
  EXPECT_NEAR(desk.map_view().View().Center().lon, east_edge.lon, 1e-6);
  EXPECT_NEAR(desk.map_view().View().Center().lat, 0, 1e-6);

  ASSERT_TRUE(desk.Execute("map.pan.west").ok());
  ASSERT_TRUE(desk.Execute("map.pan.north").ok());
  EXPECT_NEAR(desk.map_view().View().Center().lat, north_edge.lat, 1e-6);
  EXPECT_NEAR(desk.map_view().View().Center().lon, 0, 1e-6);
}

// Rotate Right turns the chart clockwise in 15 degree steps about the centre;
// North Up is available only while the chart is turned, and undoes it.
TEST_F(DeskTest, RotateStepsAndNorthUpReturns) {
  FakeDesk fd(200, 100);
  fv::desk::Desk& desk = fd.desk();
  desk.GoTo(GeoPoint{32.0, -80.0}, 1e6);
  EXPECT_FALSE(desk.commands().IsEnabled("map.rotate.north"));
  ASSERT_TRUE(desk.Execute("map.rotate.right").ok());
  ASSERT_TRUE(desk.Execute("map.rotate.right").ok());
  EXPECT_DOUBLE_EQ(desk.map_view().View().Rotation(), 30.0);
  EXPECT_NEAR(desk.map_view().View().Center().lat, 32.0, 1e-9);
  EXPECT_NEAR(desk.map_view().View().Center().lon, -80.0, 1e-9);
  ASSERT_TRUE(desk.Execute("map.rotate.left").ok());
  ASSERT_TRUE(desk.Execute("map.rotate.left").ok());
  ASSERT_TRUE(desk.Execute("map.rotate.left").ok());
  EXPECT_DOUBLE_EQ(desk.map_view().View().Rotation(), 345.0);
  EXPECT_TRUE(desk.commands().IsEnabled("map.rotate.north"));
  ASSERT_TRUE(desk.Execute("map.rotate.north").ok());
  EXPECT_DOUBLE_EQ(desk.map_view().View().Rotation(), 0.0);
  EXPECT_NEAR(desk.map_view().View().Center().lat, 32.0, 1e-9);
}

// Larger and Smaller Chart Symbols step by 1.25 within [0.2, 8], Actual
// Symbol Size returns to 1, and the scale survives in the user settings.
TEST_F(DeskTest, ChartSymbolScaleStepsClampsAndPersists) {
  fv::desk::UserSettings user;
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  desk.SetUserSettings(&user);
  EXPECT_DOUBLE_EQ(desk.SymbolScale(), 1.0);
  EXPECT_FALSE(desk.commands().IsEnabled("view.symbols_actual"));
  ASSERT_TRUE(desk.Execute("view.symbols_larger").ok());
  EXPECT_DOUBLE_EQ(desk.SymbolScale(), 1.25);
  ASSERT_TRUE(desk.Execute("view.symbols_smaller").ok());
  EXPECT_DOUBLE_EQ(desk.SymbolScale(), 1.0);
  for (int i = 0; i < 20; ++i) desk.Execute("view.symbols_larger");
  EXPECT_DOUBLE_EQ(desk.SymbolScale(), 8.0);
  EXPECT_FALSE(desk.commands().IsEnabled("view.symbols_larger"));
  for (int i = 0; i < 40; ++i) desk.Execute("view.symbols_smaller");
  EXPECT_DOUBLE_EQ(desk.SymbolScale(), 0.2);
  ASSERT_TRUE(desk.Execute("view.symbols_larger").ok());
  EXPECT_TRUE(desk.commands().IsEnabled("view.symbols_actual"));

  FakeDesk again;
  again.desk().SetUserSettings(&user);
  EXPECT_DOUBLE_EQ(again.desk().SymbolScale(), 0.25);
  ASSERT_TRUE(again.desk().Execute("view.symbols_actual").ok());
  EXPECT_DOUBLE_EQ(again.desk().SymbolScale(), 1.0);
}

TEST_F(DeskTest, FeedbackReachesTheStatusBarAndElevationNeedsDted) {
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  desk.SetFeedback("Click to add a point");
  EXPECT_EQ(desk.CurrentStatus().feedback, "Click to add a point");
  desk.SetFeedback("");
  EXPECT_TRUE(desk.CurrentStatus().feedback.empty());
  double feet = 0;
  EXPECT_FALSE(desk.ElevationFeetAt(GeoPoint{32.6, -80.1}, &feet));
}

// MARK: Building the catalog

TEST_F(DeskTest, MapDataSourcesCreatesACatalogAndGeneratesCoverage) {
  Scratch dir;
  const std::string root = dir.Path("data");
  std::filesystem::create_directories(root + "/sub");
  std::filesystem::create_directories(root + "/rpf");
  std::filesystem::create_directories(root + "/enc");
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  ASSERT_TRUE(desk.AvailableGroups().empty());
  EXPECT_FALSE(desk.commands().IsEnabled("map.generate_coverage"));

  // Cancelling the new-catalog chooser shows nothing.
  ASSERT_TRUE(fd.Run({"map.sources"}).ok());
  EXPECT_EQ(fd.shell().data_sources_shown, 0);
  EXPECT_EQ(desk.catalog_path(), "");

  fd.shell().save_spec = dir.Path("new.sqlite");
  ASSERT_TRUE(fd.Run({"map.sources"}).ok());
  EXPECT_EQ(fd.shell().data_sources_shown, 1);
  EXPECT_EQ(desk.catalog_path(), dir.Path("new.sqlite"));
  EXPECT_TRUE(desk.ScanRoots().empty());

  ASSERT_TRUE(desk.AddScanRoot(root + "/").ok());
  EXPECT_EQ(desk.ScanRoots(), std::vector<std::string>{root});
  // A format folder the root's scan reads is refused.
  EXPECT_FALSE(desk.AddScanRoot(root + "/rpf").ok());
  EXPECT_FALSE(desk.AddScanRoot(dir.Path("missing")).ok());
  EXPECT_EQ(desk.ScanRoots(), std::vector<std::string>{root});

  ASSERT_TRUE(fd.Run({"map.generate_coverage"}).ok());
  EXPECT_TRUE(desk.Building());
  EXPECT_FALSE(desk.commands().IsEnabled("map.generate_coverage"));
  EXPECT_FALSE(desk.commands().IsEnabled("map.sources"));
  EXPECT_FALSE(desk.commands().IsEnabled("map.catalog_open"));
  desk.WaitForCatalogBuild();
  EXPECT_TRUE(fd.shell().errors.empty());
  EXPECT_EQ(GroupItems(desk), (std::vector<std::string>{"map.group.raster", "map.group.enc"}));
  ASSERT_EQ(fd.shell().notices.size(), 1u);
  EXPECT_EQ(fd.shell().notices[0], "Catalogued 4 frames from 2 sources.");
  // The catalog had no data before, so the view moves onto it.
  EXPECT_NEAR(desk.map_view().View().Center().lat, 32, 1e-9);
  EXPECT_NEAR(desk.map_view().View().Center().lon, -80, 1e-9);

  // Generating again replaces the coverage rather than adding to it.
  ASSERT_TRUE(fd.Run({"map.generate_coverage"}).ok());
  desk.WaitForCatalogBuild();
  ASSERT_EQ(fd.shell().notices.size(), 2u);
  EXPECT_EQ(fd.shell().notices[1], "Catalogued 4 frames from 2 sources.");
  std::vector<fv::DataSourceRow> sources;
  ASSERT_TRUE(desk.catalog()->DataSources(&sources).ok());
  ASSERT_EQ(sources.size(), 2u);
  // Each format is catalogued from its own folder.
  for (const fv::DataSourceRow& r : sources) EXPECT_EQ(r.path, root + "/" + (r.format == "cadrg" ? "rpf" : "enc"));
}

TEST_F(DeskTest, GenerateCoverageNamesTheFoldersItLooksFor) {
  Scratch dir;
  const std::string root = dir.Path("data");
  std::filesystem::create_directories(root + "/intel");
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  fd.shell().save_spec = dir.Path("new.sqlite");
  ASSERT_TRUE(fd.Run({"map.sources"}).ok());
  ASSERT_TRUE(desk.AddScanRoot(root).ok());
  ASSERT_TRUE(fd.Run({"map.generate_coverage"}).ok());
  EXPECT_FALSE(desk.Building());
  ASSERT_EQ(fd.shell().errors.size(), 1u);
  const std::string& message = fd.shell().errors[0].message;
  EXPECT_NE(message.find(root), std::string::npos) << message;
  EXPECT_NE(message.find("rpf"), std::string::npos) << message;
}

TEST_F(DeskTest, AnOldCatalogOffersItsSourceDirectories) {
  Scratch dir;
  const std::string path = dir.Path("catalog.sqlite");
  {
    fv::Catalog cat;
    ASSERT_TRUE(cat.Open(path).ok());
    AddSource(cat, "cadrg");
    AddSource(cat, "enc");
  }
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  ASSERT_TRUE(desk.OpenCatalog(path).ok());
  ASSERT_EQ(GroupItems(desk).size(), 2u);
  // enc sits in its conventional enc/ subdirectory, so /stub is the root.
  EXPECT_EQ(desk.ScanRoots(), std::vector<std::string>{"/stub"});

  // An unreachable directory refuses the whole generation; nothing is lost.
  ASSERT_TRUE(fd.Run({"map.generate_coverage"}).ok());
  EXPECT_FALSE(desk.Building());
  ASSERT_EQ(fd.shell().errors.size(), 1u);
  EXPECT_NE(fd.shell().errors[0].message.find("/stub"), std::string::npos);
  ASSERT_EQ(GroupItems(desk).size(), 2u);

  // Emptying the list and generating leaves an empty catalog.
  ASSERT_TRUE(desk.RemoveScanRoot("/stub").ok());
  EXPECT_TRUE(desk.ScanRoots().empty());
  ASSERT_TRUE(desk.GenerateCoverage().ok());
  desk.WaitForCatalogBuild();
  std::vector<fv::DataSourceRow> sources;
  ASSERT_TRUE(desk.catalog()->DataSources(&sources).ok());
  EXPECT_TRUE(sources.empty());
  EXPECT_TRUE(GroupItems(desk).empty());
  EXPECT_EQ(fd.shell().notices.back(), "No map data found.");
}

TEST_F(DeskTest, AddingAParentReplacesTheDirectoriesInsideIt) {
  Scratch dir;
  std::filesystem::create_directories(dir.Path("data/enc/a"));
  std::filesystem::create_directories(dir.Path("data/regions"));
  std::filesystem::create_directories(dir.Path("other"));
  FakeDesk fd;
  fv::desk::Desk& desk = fd.desk();
  fd.shell().save_spec = dir.Path("new.sqlite");
  ASSERT_TRUE(fd.Run({"map.sources"}).ok());
  ASSERT_TRUE(desk.AddScanRoot(dir.Path("data/enc/a")).ok());
  ASSERT_TRUE(desk.AddScanRoot(dir.Path("other")).ok());
  ASSERT_TRUE(desk.AddScanRoot(dir.Path("data/regions")).ok());
  // data's scan reads data/enc, which holds data/enc/a; data/regions is beside
  // the format folders and keeps its own entry.
  ASSERT_TRUE(desk.AddScanRoot(dir.Path("data")).ok());
  EXPECT_EQ(desk.ScanRoots(), (std::vector<std::string>{dir.Path("data"), dir.Path("data/regions"),
                                                         dir.Path("other")}));
  EXPECT_FALSE(desk.AddScanRoot(dir.Path("data/enc/a")).ok());
}

TEST_F(DeskTest, OpenMapCatalogReportsAFileThatIsNotACatalog) {
  FakeDesk fd;
  fd.shell().files_to_open = {"/nonexistent/catalog.sqlite"};
  ASSERT_TRUE(fd.Run({"map.catalog_open"}).ok());
  ASSERT_EQ(fd.shell().errors.size(), 1u);
  EXPECT_EQ(fd.desk().catalog_path(), "");
}

}  // namespace
