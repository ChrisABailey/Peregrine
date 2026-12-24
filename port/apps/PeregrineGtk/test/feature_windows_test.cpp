// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// feature_windows_test.cpp — the windows the core opens for feature layers
/// (layers, Properties and its tabs, form, table, feature style, new layer),
/// Go To / Find, the options and profile windows, and the window title, driven through a
/// real DeskHost and a shown map window on the Charleston rivers sample. Needs
/// a display (run under xvfb-run).

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

#include "fv_desk_layer_properties.h"
#include "fv_desk_query.h"
#include "map_window.h"
#include "test/test_support.h"

namespace fs = std::filesystem;

namespace peregrine {
namespace {

using test::Drain;
using test::Scratch;
using test::SpinUntil;

/// A shown map window with a copy of the rivers sample open and current.
class FeatureWindowsTest : public test::DisplayTest {
 protected:
  void SetUp() override {
    test::DisplayTest::SetUp();
    if (IsSkipped()) return;
    window_ = std::make_unique<MapWindow>();
    window_->present();
    rivers_ = scratch_.Path("rivers.geojson");
    fs::copy_file(FV_FEATURE_RIVERS, rivers_);
    ASSERT_EQ(host().OpenOverlayFile(rivers_), "");
  }

  void TearDown() override {
    if (!window_) return;
    host().WaitForRender();
    window_.reset();
    Drain();
  }

  fv::desk::DeskHost& host() { return window_->host(); }
  MapWindow& window() { return *window_; }

  Scratch scratch_;
  std::string rivers_;
  std::unique_ptr<MapWindow> window_;
};

TEST_F(FeatureWindowsTest, TitleNamesTheOpenFile) {
  EXPECT_TRUE(SpinUntil([&] { return window().get_title() == "rivers.geojson"; }))
      << window().get_title();
}

TEST_F(FeatureWindowsTest, LayersPanelListsTheStackAndHidesALayer) {
  window().Execute("overlay.layers");
  LayersPanel& layers = window().layers_panel();
  ASSERT_TRUE(SpinUntil([&] { return layers.get_visible(); }));
  const int count = host().LayerCount();
  ASSERT_GE(count, 1);
  EXPECT_NE(layers.list().get_row_at_index(count - 1), nullptr);
  EXPECT_EQ(layers.list().get_row_at_index(count), nullptr);

  int row = -1;
  for (int i = 0; i < count; ++i)
    if (host().LayerName(i) == "Charleston rivers") row = i;
  ASSERT_GE(row, 0);
  auto* box = dynamic_cast<Gtk::Box*>(layers.list().get_row_at_index(row)->get_child());
  ASSERT_NE(box, nullptr);
  auto* visible = dynamic_cast<Gtk::CheckButton*>(box->get_first_child());
  ASSERT_NE(visible, nullptr);
  EXPECT_TRUE(visible->get_active());
  visible->set_active(false);
  EXPECT_FALSE(host().LayerVisible(row));

}

TEST_F(FeatureWindowsTest, LayersPanelDocksAtTheRightAndTogglesFromTheToolbar) {
  LayersPanel& layers = window().layers_panel();
  EXPECT_EQ(window().split().get_end_child(), &layers);
  // Earlier tests leave the remembered state showing.
  window().SetLayersShown(false);
  EXPECT_FALSE(layers.get_visible());
  EXPECT_FALSE(host().IsChecked("overlay.layers_panel"));

  window().Execute("overlay.layers_panel");
  ASSERT_TRUE(SpinUntil([&] { return layers.get_visible(); }));
  EXPECT_TRUE(host().IsChecked("overlay.layers_panel"));
  ASSERT_TRUE(SpinUntil([&] { return layers.get_width() > 0; }));
  // The panel sits right of the map, inside the window.
  EXPECT_GE(window().split().get_position(), window().canvas().get_width());
  EXPECT_LE(window().split().get_position() + layers.get_width(), window().get_width());

  // A new window opens with the panel the last one left showing.
  {
    MapWindow next;
    EXPECT_TRUE(next.layers_panel().get_visible());
  }
  window().Execute("overlay.layers_panel");
  ASSERT_TRUE(SpinUntil([&] { return !layers.get_visible(); }));
  EXPECT_FALSE(host().IsChecked("overlay.layers_panel"));
  {
    MapWindow next;
    EXPECT_FALSE(next.layers_panel().get_visible());
  }
}

TEST_F(FeatureWindowsTest, SourcesViewGroupsLayersUnderTheirFile) {
  window().Execute("overlay.layers");
  LayersPanel& layers = window().layers_panel();
  ASSERT_TRUE(SpinUntil([&] { return layers.get_visible(); }));
  layers.ShowView("sources");
  ASSERT_GE(host().SourceCount(), 1);
  EXPECT_EQ(host().SourceName(0), "rivers.geojson");
  // Every source here has one layer, whose rules are under it; all are expanded.
  int rows = 0;
  for (int i = 0; i < host().SourceCount(); ++i) {
    ASSERT_EQ(host().SourceLayerCount(i), 1);
    const int layer = host().SourceLayerRow(i, 0);
    rows += 2 + host().RuleCount(layer) + host().SublayerCount(layer);
  }
  EXPECT_NE(layers.sources_list().get_row_at_index(rows - 1), nullptr);
  EXPECT_EQ(layers.sources_list().get_row_at_index(rows), nullptr);
  EXPECT_EQ(layers.SourceEntry(0), std::make_pair(0, -1));
  EXPECT_EQ(layers.SourceEntry(1), std::make_pair(0, host().SourceLayerRow(0, 0)));

  layers.SetExpanded(0, false);
  EXPECT_EQ(layers.sources_list().get_row_at_index(rows - 1), nullptr);
  layers.SetExpanded(0, true);

  // The source's check box hides its layers.
  auto* box = dynamic_cast<Gtk::Box*>(layers.sources_list().get_row_at_index(0)->get_child());
  ASSERT_NE(box, nullptr);
  auto* visible = dynamic_cast<Gtk::CheckButton*>(box->get_first_child()->get_next_sibling());
  ASSERT_NE(visible, nullptr);
  EXPECT_TRUE(visible->get_active());
  visible->set_active(false);
  EXPECT_EQ(host().SourceShown(0), 0);
  EXPECT_FALSE(host().LayerVisible(host().SourceLayerRow(0, 0)));
  Drain();

  // The layer's menu comes from DeskKit; Properties opens the sheet.
  layers.ShowMenuAt(1, 10, 10);
  auto model = layers.menu().get_menu_model();
  ASSERT_TRUE(model);
  EXPECT_GT(model->get_n_items(), 2);
  EXPECT_TRUE(layers.activate_action("ctx.layers.properties"));
  ASSERT_TRUE(SpinUntil([&] { return window().properties_window() != nullptr; }));
  PropertiesWindow& sheet = *window().properties_window();
  EXPECT_EQ(sheet.get_title(), "Layer Properties — Charleston rivers");
  EXPECT_NE(sheet.grid().get_child_at(1, 1), nullptr);
  layers.menu().popdown();
}

TEST_F(FeatureWindowsTest, SourcesViewListsAndMovesALayersRules) {
  window().Execute("overlay.layers");
  LayersPanel& layers = window().layers_panel();
  ASSERT_TRUE(SpinUntil([&] { return layers.get_visible(); }));
  layers.ShowView("sources");
  ASSERT_TRUE(SpinUntil([&] { return host().SourceCount() > 0; }));
  const int layer = host().SourceLayerRow(0, 0);
  ASSERT_EQ(host().AddRule(layer, "Marks", "circle"), "");
  layers.Reload();
  const int rules = host().RuleCount(layer);
  ASSERT_GE(rules, 2);
  for (int r = 0; r < rules; ++r) {
    EXPECT_EQ(layers.RuleEntry(2 + r), r);
    EXPECT_EQ(layers.SourceEntry(2 + r), std::make_pair(0, layer));
  }
  EXPECT_EQ(layers.RuleEntry(1), -1);

  // Selecting a rule makes it current; Move Down swaps it with the next.
  layers.sources_list().select_row(*layers.sources_list().get_row_at_index(2));
  EXPECT_EQ(host().CurrentRule(), 0);
  Drain();
  EXPECT_FALSE(layers.up_button().get_sensitive());
  ASSERT_TRUE(layers.down_button().get_sensitive());
  const std::string first = host().RuleName(layer, 0);
  EXPECT_TRUE(layers.MoveSelectedSourceRow(+1));
  EXPECT_EQ(host().RuleName(layer, 1), first);
  ASSERT_NE(layers.sources_list().get_selected_row(), nullptr);
  EXPECT_EQ(layers.sources_list().get_selected_row()->get_index(), 3);

  // Its check box hides it alone.
  auto* box = dynamic_cast<Gtk::Box*>(layers.sources_list().get_row_at_index(3)->get_child());
  ASSERT_NE(box, nullptr);
  auto* visible = dynamic_cast<Gtk::CheckButton*>(box->get_first_child());
  ASSERT_NE(visible, nullptr);
  visible->set_active(!host().RuleShown(layer, 1));
  EXPECT_FALSE(host().RuleShown(layer, 1));
  EXPECT_TRUE(host().LayerVisible(layer));
  Drain();

  // The menu is the rule's; Duplicate acts on it.
  layers.ShowMenuAt(3, 10, 10);
  EXPECT_TRUE(layers.activate_action("ctx.layers.rule.duplicate"));
  EXPECT_TRUE(SpinUntil([&] { return host().RuleCount(layer) == rules + 1; }));
  layers.menu().popdown();

  // Collapsing the layer takes its rules away and selects the layer.
  layers.SetRowExpanded(1, false);
  EXPECT_EQ(layers.RuleEntry(2), -1);
  EXPECT_EQ(layers.sources_list().get_selected_row()->get_index(), 1);
}

TEST_F(FeatureWindowsTest, TableFiltersSelectsAndOpensTheForm) {
  window().Execute("overlay.attribute_table");
  ASSERT_TRUE(SpinUntil([&] { return window().attribute_table_window() != nullptr; }));
  AttributeTableWindow& table = *window().attribute_table_window();
  EXPECT_EQ(table.get_title(), "Attributes — Charleston rivers");
  EXPECT_EQ(table.row_count(), 3);
  EXPECT_EQ(table.count_text(), "3 features");
  EXPECT_EQ(table.view().get_columns()->get_n_items(), 3u);

  table.SetFilter("Cooper");
  EXPECT_EQ(table.row_count(), 1);
  table.SelectRow(0);
  EXPECT_EQ(host().SelectedTableRow(), 0);
  EXPECT_EQ(host().TableCell(0, 0), "Cooper River");

  table.EditRow(0);
  ASSERT_TRUE(SpinUntil([&] { return window().feature_form_window() != nullptr; }));
  FeatureFormWindow& form = *window().feature_form_window();
  EXPECT_EQ(form.get_title(), "Edit Feature — Cooper River");
  auto* depth = dynamic_cast<Gtk::Entry*>(form.editor(1));
  ASSERT_NE(depth, nullptr);
  EXPECT_EQ(depth->get_text(), "12");

  depth->set_text("-1");
  EXPECT_FALSE(form.Apply());
  EXPECT_NE(form.message(), "");
  depth = dynamic_cast<Gtk::Entry*>(form.editor(1));
  ASSERT_NE(depth, nullptr);
  depth->set_text("13.5");
  form.Ok();
  EXPECT_FALSE(form.get_visible());
  EXPECT_FALSE(host().FeatureFormOpen());
  ASSERT_TRUE(SpinUntil([&] { return host().TableCell(0, 1) == "13.5"; }));

  table.close();
  EXPECT_FALSE(host().AttributeTableOpen());
}

TEST_F(FeatureWindowsTest, SymbologyTabClassifiesGraduatedAndApplies) {
  window().Execute("overlay.style");
  ASSERT_TRUE(SpinUntil([&] { return window().properties_window() != nullptr; }));
  PropertiesWindow& props = *window().properties_window();
  EXPECT_EQ(props.get_title(), "Layer Properties — Charleston rivers");
  // Every tab the host lists has a page.
  EXPECT_EQ(props.notebook().get_n_pages(), host().LayerPropertiesTabCount());
  EXPECT_EQ(host().LayerPropertiesTabCount(), 8);
  EXPECT_EQ(props.current_tab(), static_cast<int>(fv::desk::PropertiesTab::kSymbology));
  ASSERT_NE(props.symbology(), nullptr);
  LayerStylePanel& style = *props.symbology();
  EXPECT_FALSE(style.field().get_visible());
  ASSERT_NE(style.symbol_grid(), nullptr);

  style.renderer().set_selected(2);
  ASSERT_TRUE(SpinUntil([&] { return host().StyleRenderer() == 2 && style.field().get_visible(); }));
  style.field().set_selected(1);
  ASSERT_TRUE(SpinUntil([&] { return host().StyleField() == "flow"; }));
  style.classify_button().activate();
  Drain();
  // A class per river (three features), then "Other", one legend row each.
  const int entries = host().StyleEntryCount();
  EXPECT_EQ(entries, 4);
  EXPECT_TRUE(host().StyleEntryIsOther(entries - 1));
  EXPECT_NE(style.legend().get_row_at_index(entries - 1), nullptr);
  EXPECT_EQ(style.legend().get_row_at_index(entries), nullptr);
  style.SelectEntry(1);
  EXPECT_NE(style.symbol_grid()->get_child_at(1, 1), nullptr);

  // Labels are their own tab over the same draft.
  ASSERT_TRUE(props.ShowTab(static_cast<int>(fv::desk::PropertiesTab::kLabels)));
  ASSERT_NE(props.labels(), nullptr);
  props.labels()->label_field().set_selected(1);
  ASSERT_TRUE(SpinUntil([&] { return host().StyleLabelField() == host().StyleLabelFieldName(0); }));

  EXPECT_TRUE(host().LayerStyleDirty());
  EXPECT_TRUE(host().LayerPropertiesDirty());
  props.Ok();
  EXPECT_FALSE(props.get_visible());
  EXPECT_FALSE(host().LayerStyleOpen());
  EXPECT_FALSE(host().LayerGeneralOpen());
}

TEST_F(FeatureWindowsTest, FieldsTabAddsAndDropsFieldsAskingFirst) {
  window().Execute("overlay.fields");
  ASSERT_TRUE(SpinUntil([&] { return window().properties_window() != nullptr; }));
  PropertiesWindow& props = *window().properties_window();
  EXPECT_EQ(props.current_tab(), static_cast<int>(fv::desk::PropertiesTab::kFields));
  ASSERT_NE(props.fields(), nullptr);
  LayerFieldsPanel& fields = *props.fields();
  EXPECT_EQ(fields.selected(), 0);
  EXPECT_EQ(fields.name_entry().get_text().raw(), host().LayerFieldName(0));

  fields.AddField();
  EXPECT_EQ(fields.selected(), 3);
  fields.name_entry().set_text("kind");
  fields.CommitEditor();
  Drain();
  EXPECT_EQ(host().LayerFieldName(3), "kind");

  // Dropping "flow" loses its values, so applying asks first.
  fields.SelectField(2);
  Drain();
  EXPECT_EQ(fields.selected(), 2);
  EXPECT_EQ(host().RemoveLayerField(2), "");
  fields.Reload();
  std::string asked;
  props.set_confirm([&asked](const std::string& loss) {
    asked = loss;
    return false;
  });
  EXPECT_FALSE(props.Apply());
  EXPECT_NE(asked, "");
  EXPECT_TRUE(host().LayerFieldsDirty());
  props.set_confirm([](const std::string&) { return true; });
  EXPECT_TRUE(props.Apply());
  Drain();
  EXPECT_EQ(props.message(), "");
  EXPECT_FALSE(host().LayerFieldsDirty());
  // The style tabs follow the new fields.
  EXPECT_NE(props.symbology(), nullptr);
  props.close();
  EXPECT_FALSE(host().LayerFieldsOpen());
}

TEST_F(FeatureWindowsTest, GeneralTabRenamesAndSetsTheScaleRange) {
  window().Execute("layers.properties");
  ASSERT_TRUE(SpinUntil([&] { return window().properties_window() != nullptr; }));
  PropertiesWindow& props = *window().properties_window();
  EXPECT_EQ(props.current_tab(), static_cast<int>(fv::desk::PropertiesTab::kGeneral));
  EXPECT_EQ(props.name_entry().get_text().raw(), "Charleston rivers");
  EXPECT_EQ(props.min_scale_entry().get_text().raw(), "");

  props.min_scale_entry().set_text("1:10,000");
  props.max_scale_entry().set_text("1:50,000");
  EXPECT_FALSE(props.Apply());  // never drawn: refused
  EXPECT_NE(props.message(), "");

  props.name_entry().set_text("Rivers");
  props.description_view().get_buffer()->set_text("Cooper, Ashley and Wando");
  props.min_scale_entry().set_text("500000");
  props.max_scale_entry().set_text("");
  EXPECT_TRUE(props.Apply());
  EXPECT_EQ(props.message(), "");
  EXPECT_EQ(props.min_scale_entry().get_text().raw(), "1:500,000");
  EXPECT_EQ(props.get_title(), "Layer Properties — Rivers");
  ASSERT_TRUE(SpinUntil([&] { return host().LayerName(0) == "Rivers"; }));
  EXPECT_TRUE(host().LayerDirty(0));
  props.close();
}

TEST_F(FeatureWindowsTest, DisplayAndSelectionTabsWriteTheDraft) {
  window().Execute("layers.properties");
  ASSERT_TRUE(SpinUntil([&] { return window().properties_window() != nullptr; }));
  PropertiesWindow& props = *window().properties_window();
  ASSERT_TRUE(props.ShowTab(static_cast<int>(fv::desk::PropertiesTab::kDisplay)));
  EXPECT_EQ(props.opacity_text(), "100%");
  props.opacity_scale().set_value(50);
  EXPECT_EQ(props.opacity_text(), "50%");
  EXPECT_EQ(host().LayerDisplayFieldName(0), "name");
  props.hyperlink_drop_down().set_selected(1);  // item 0 is None
  EXPECT_EQ(props.message(), "");

  ASSERT_TRUE(props.ShowTab(static_cast<int>(fv::desk::PropertiesTab::kSelection)));
  EXPECT_TRUE(props.default_selection_button().get_active());
  EXPECT_FALSE(props.selection_width_entry().get_sensitive());
  EXPECT_EQ(props.selection_count_text(), "0 features are selected.");
  props.own_selection_button().set_active(true);
  EXPECT_TRUE(props.selection_width_entry().get_sensitive());
  props.selection_width_entry().set_text("wide");
  EXPECT_FALSE(props.Apply());
  EXPECT_NE(props.message(), "");
  props.selection_width_entry().set_text("3");
  EXPECT_TRUE(props.Apply());
  EXPECT_EQ(props.message(), "");
  EXPECT_EQ(host().LayerDisplayOpacity(), 50);
  EXPECT_EQ(host().LayerDisplayHyperlinkField(), "name");
  EXPECT_FALSE(host().LayerSelectionUsesDefault());
  EXPECT_EQ(host().LayerSelectionWidth(), 3);
  EXPECT_EQ(props.opacity_text(), "50%");
  props.close();
}

TEST_F(FeatureWindowsTest, DefinitionQueryBuildsClausesAndVerifies) {
  window().Execute("layers.properties");
  ASSERT_TRUE(SpinUntil([&] { return window().properties_window() != nullptr; }));
  PropertiesWindow& props = *window().properties_window();
  ASSERT_TRUE(props.ShowTab(static_cast<int>(fv::desk::PropertiesTab::kDefinitionQuery)));
  ASSERT_NE(props.definition_query(), nullptr);
  QueryBuilderPanel& query = *props.definition_query();
  EXPECT_EQ(query.clause_count(), 0);
  EXPECT_EQ(query.sentence_text(), "Every feature");

  query.AddClause();
  ASSERT_EQ(query.clause_count(), 1);
  query.field_drop_down(0).set_selected(2);  // flow
  query.op_drop_down(0).set_selected(static_cast<guint>(fv::desk::QueryOp::kGreaterEqual));
  query.value_entry(0).set_text("40");
  query.CommitClause(0);
  EXPECT_EQ(query.sentence_text(), "flow \u2265 40");
  query.Verify();
  EXPECT_EQ(query.verify_text(), "2 of 3 features match");

  // The − button removes its clause once its click has returned.
  query.RemoveClause(0);
  EXPECT_EQ(query.clause_count(), 0);
  query.expression_entry().set_text(R"(["any", ["has", "name"], ["==", ["get", "depth"], 6]])");
  query.CommitPending();
  ASSERT_EQ(query.clause_count(), 2);
  EXPECT_EQ(query.match_drop_down().get_selected(), 1u);
  EXPECT_EQ(query.value_entry(1).get_text().raw(), "6");

  EXPECT_TRUE(host().LayerPropertiesDirty());
  EXPECT_TRUE(props.Apply());
  EXPECT_FALSE(host().LayerPropertiesDirty());
  EXPECT_EQ(props.definition_query()->clause_count(), 2);
  props.close();
  EXPECT_FALSE(host().QueryOpen(fv::desk::DeskHost::kQueryDefinition));
}

TEST_F(FeatureWindowsTest, StyleThisFeatureTakesTheStyleTabsAway) {
  window().Execute("layers.properties");
  ASSERT_TRUE(SpinUntil([&] { return window().properties_window() != nullptr; }));
  PropertiesWindow& props = *window().properties_window();
  window().Execute("overlay.attribute_table");
  ASSERT_TRUE(SpinUntil([&] { return host().AttributeTableOpen(); }));
  ASSERT_EQ(host().SelectTableRow(0), "");
  window().Execute("overlay.style_feature");
  ASSERT_TRUE(SpinUntil([&] { return window().layer_style_window() != nullptr; }));
  LayerStyleWindow& feature = *window().layer_style_window();
  EXPECT_TRUE(feature.get_visible());
  EXPECT_TRUE(host().LayerStyleIsFeature());
  ASSERT_TRUE(SpinUntil([&] { return props.symbology() == nullptr; }));
  EXPECT_EQ(props.notebook().get_n_pages(), host().LayerPropertiesTabCount());
  EXPECT_EQ(host().LayerPropertiesTabCount(), 6);

  // Properties takes the style back; the feature's dialog goes.
  window().Execute("overlay.style");
  ASSERT_TRUE(SpinUntil([&] { return props.symbology() != nullptr && !feature.get_visible(); }));
  props.close();
}

TEST_F(FeatureWindowsTest, NewLayerCreatesAndOpensAFile) {
  window().Execute("overlay.new_layer");
  ASSERT_TRUE(SpinUntil([&] { return window().new_layer_window() != nullptr; }));
  NewLayerWindow& dialog = *window().new_layer_window();
  EXPECT_FALSE(dialog.Create());  // no file chosen
  EXPECT_NE(dialog.message(), "");

  dialog.template_drop_down().set_selected(3);  // Rivers
  EXPECT_EQ(host().NewLayerTemplate(), 3);
  EXPECT_NE(dialog.fields_text(), "No fields");
  const std::string path = scratch_.Path("streams.gpkg");
  host().SetNewLayerPath(path);
  dialog.name_entry().set_text("Streams");
  const int before = host().LayerCount();
  EXPECT_TRUE(dialog.Create()) << dialog.message();
  EXPECT_FALSE(dialog.get_visible());
  EXPECT_TRUE(fs::exists(path));
  ASSERT_TRUE(SpinUntil([&] { return host().LayerCount() == before + 1; }));
}

TEST_F(FeatureWindowsTest, OptionsWindowEditsAPageAndDiscardsOnClose) {
  window().Execute("map.options");
  ASSERT_TRUE(SpinUntil([&] { return window().options_window(fv::desk::kOptionsMap) != nullptr; }));
  OptionsWindow& options = *window().options_window(fv::desk::kOptionsMap);
  EXPECT_EQ(options.get_title(), "Map Options");
  ASSERT_GT(host().OptionsPageCount(fv::desk::kOptionsMap), 0);
  EXPECT_FALSE(options.apply_button().get_sensitive());

  // The first check box on any page: toggling it makes the model dirty.
  std::string key;
  for (int p = 0; key.empty() && p < host().OptionsPageCount(fv::desk::kOptionsMap); ++p) {
    for (int i = 0; i < host().OptionsFieldCount(fv::desk::kOptionsMap, p); ++i) {
      const fv::desk::HostOptionsField f = host().OptionsFieldAt(fv::desk::kOptionsMap, p, i);
      if (f.type != fv::desk::kFieldBool) continue;
      options.SelectPage(p);
      key = f.key;
      break;
    }
  }
  ASSERT_FALSE(key.empty()) << "no check box on the map options";
  auto* check = dynamic_cast<Gtk::CheckButton*>(options.control(key));
  ASSERT_NE(check, nullptr);
  check->set_active(!check->get_active());
  EXPECT_TRUE(host().OptionsDirty(fv::desk::kOptionsMap));
  EXPECT_TRUE(options.apply_button().get_sensitive());

  options.close();
  EXPECT_FALSE(host().OptionsOpen(fv::desk::kOptionsMap));
}

TEST_F(FeatureWindowsTest, ProfileWindowWithoutARouteShowsItsMessage) {
  ProfileWindow profile(host(), window());
  profile.present();
  Drain();
  EXPECT_EQ(profile.get_title(), "Terrain Profile");
  profile.SetCursor(10.0);
  EXPECT_EQ(profile.readout(), "");
  profile.close();
}

TEST_F(FeatureWindowsTest, FindListsGroupsAndGoesToACoordinate) {
  window().Execute("map.goto");
  ASSERT_TRUE(SpinUntil([&] { return window().find_window() != nullptr; }));
  FindWindow& find = *window().find_window();
  EXPECT_EQ(find.get_title(), "Go To / Find");
  find.SetViewOnly(false);

  find.SearchFor("River");
  ASSERT_GE(find.line_count(), 4) << find.status_text();
  EXPECT_EQ(find.heading_at(0), "Overlays");
  EXPECT_FALSE(find.go_button().get_sensitive());
  find.SelectLine(0);
  EXPECT_EQ(find.selected_line(), 1) << "a heading is stepped over";
  EXPECT_TRUE(find.go_button().get_sensitive());

  find.SearchFor("32.7 -79.9");
  ASSERT_EQ(find.line_count(), 2);
  EXPECT_EQ(find.heading_at(0), "Location");
  find.Activate();
  EXPECT_NEAR(host().CenterLat(), 32.7, 1e-6);
  EXPECT_NEAR(host().CenterLon(), -79.9, 1e-6);

  find.SearchFor("");
  EXPECT_EQ(find.line_count(), 0);
  find.close();
  window().Execute("map.goto");
  EXPECT_TRUE(SpinUntil([&] { return find.get_visible(); })) << "the closed window comes back";
}

TEST_F(FeatureWindowsTest, EveryToolbarIconHasArt) {
  auto theme = Gtk::IconTheme::get_for_display(window().get_display());
  if (!theme->has_icon("zoom-in-symbolic")) GTEST_SKIP() << "no symbolic icon theme installed";
  for (const auto& [name, icon] : IconNames()) EXPECT_TRUE(theme->has_icon(icon)) << name << " -> " << icon;
}

}  // namespace
}  // namespace peregrine
