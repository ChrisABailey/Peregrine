// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// map_window.h — one map window, the counterpart of MapWindowController.swift.
#pragma once

#include <gtkmm.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "add_web_layer_window.h"
#include "attribute_table_window.h"
#include "data_sources_window.h"
#include "dialogs.h"
#include "feature_form_window.h"
#include "find_window.h"
#include "fv_desk_host.h"
#include "item_info_window.h"
#include "properties_window.h"
#include "layer_style_window.h"
#include "layers_panel.h"
#include "main_menu.h"
#include "map_canvas.h"
#include "new_layer_window.h"
#include "options_window.h"
#include "ownship_window.h"
#include "profile_window.h"

namespace peregrine {

/// Releases the reference `DeskHost::Create` returned.
struct DeskHostRelease {
  void operator()(fv::desk::DeskHost* host) const { fv_desk_host_release(host); }
};

/// The map widget, with the layers panel docked at its right, over a status
/// bar (feedback from the map and overlays on the left, scale and series in
/// the centre, position and terrain height under the cursor on the right),
/// under the menu bar and with the toolbar in the header bar, both generated
/// from DeskKit's model, and the dialogs the model calls for.
class MapWindow : public Gtk::ApplicationWindow {
 public:
  MapWindow();
  ~MapWindow() override;

  fv::desk::DeskHost& host() { return *host_; }
  MapCanvas& canvas() { return canvas_; }

  /// Opens a catalog; on failure shows the error and keeps the current one.
  bool OpenCatalog(const std::string& path);
  /// Opens the last catalog at the last view, or the default one, which the
  /// first launch creates; shows the error.
  void OpenStartupCatalog();
  /// Saves the camera for the next launch.
  void SaveView();
  /// Moves the camera; a `scale` of 0 keeps the current one.
  void GoTo(double lat, double lon, double scale);
  void RefreshStatus();
  /// Executes a DeskKit command; shows its error, and closes the window once
  /// the quit command has closed every document.
  void Execute(const std::string& command_id);
  /// Regenerates the menu bar, toolbar and shortcuts when the model changed.
  void UpdateMenus();
  /// Help ▸ Show Log: opens today's log file in the default viewer.
  void ShowLog();
  /// Opens the core's context menu for what is under the map's point (x, y).
  /// False, opening nothing, when it has no entries.
  bool ShowMapMenu(double x, double y);
  /// The map's context menu, with the model of the last one opened.
  Gtk::PopoverMenu& map_menu() { return map_menu_; }
  /// Brings up the Map Data Sources window, reusing it when it is showing.
  void ShowDataSources();
  /// Brings up Go To / Find with its field ready to type over, reusing the window.
  void ShowFind();
  /// The Map Data Sources window, or null when it is not open.
  DataSourcesWindow* data_sources_window() { return data_sources_.get(); }
  /// The docked layers panel; hidden until shown.
  LayersPanel& layers_panel() { return *layers_; }
  /// Shows or hides the layers panel, tells the core (the toolbar toggle's
  /// checked state) and remembers the choice for the next launch.
  void SetLayersShown(bool shown);
  /// Finishes the map and the status line, for `WriteSnapshot` a frame later.
  void PrepareSnapshot();
  /// The divider between the map and the layers panel.
  Gtk::Paned& split() { return split_; }
  /// The dialogs the core opened, or null before the first time each is
  /// shown; a closed one is hidden, not destroyed.
  AddWebLayerWindow* add_web_layer_window() { return add_web_layer_.get(); }
  FindWindow* find_window() { return find_.get(); }
  FeatureFormWindow* feature_form_window() { return feature_form_.get(); }
  AttributeTableWindow* attribute_table_window() { return attribute_table_.get(); }
  LayerStyleWindow* layer_style_window() { return layer_style_.get(); }
  PropertiesWindow* properties_window() { return properties_.get(); }
  NewLayerWindow* new_layer_window() { return new_layer_.get(); }
  ProfileWindow* profile_window() { return profile_.get(); }
  OwnshipWindow* ownship_window() { return ownship_.get(); }
  ItemInfoWindow* item_info_window() { return item_info_.get(); }
  /// The options window of `kind` (a `fv::desk::HostOptionsKind`), or null.
  OptionsWindow* options_window(int kind) { return options_.at(static_cast<size_t>(kind)).get(); }
  /// The progress dialog of a running job, or null.
  JobDialog* job_dialog() { return job_dialog_.get(); }
  /// The status bar's progress of an OpenStreetMap tile build: a bar, what is
  /// being built, and Cancel. Hidden while none runs.
  Gtk::Box& job_row() { return job_row_; }
  Gtk::Label& job_label() { return job_label_; }
  Gtk::Button& job_cancel() { return job_cancel_; }
  /// Renders the current view and writes the window's content (map and
  /// status bar) to `path` as a PNG, then prints the status line to stderr.
  /// Returns the error message, or "".
  std::string WriteSnapshot(const std::string& path);

 private:
  void Handle(const fv::desk::HostTick& tick);
  void AnswerRuleRequests(const fv::desk::HostTick& tick);
  void CatalogDidChange();
  void UpdateTitle();
  void UpdateJob();
  void SetUpJobRow();
  void AnswerRequest();
  bool OnCloseRequest();
  void PresentError(const std::string& message, const std::string& detail);
  void PresentError(const std::string& message, const std::string& detail, Gtk::Window& parent);
  void PresentNotice(const std::string& notice);
  void RebuildToolbar();
  void FeaturesDidChange();
  /// Shows `window`, creating it with `make` the first time and reloading it after.
  template <typename W, typename Make>
  void ShowPanel(std::unique_ptr<W>& window, Make make);

  // Declared first so the host outlives the widgets that call it.
  std::unique_ptr<fv::desk::DeskHost, DeskHostRelease> host_;
  MapCanvas canvas_;
  CommandMenus menus_;
  Gtk::HeaderBar header_;
  Gtk::Box toolbar_{Gtk::Orientation::HORIZONTAL, 2};
  std::vector<ToolbarItem> toolbar_items_;
  std::vector<std::string> accelerated_actions_;
  Gtk::Box content_{Gtk::Orientation::VERTICAL};
  Gtk::PopoverMenuBar menu_bar_;
  /// Parented beside the map, not to it: events over a popover bubble to its
  /// parent, and the map would take them for its own. Submenus are nested, since
  /// the sliding kind moves the keyboard focus to the menu bar.
  Gtk::PopoverMenu map_menu_{Glib::RefPtr<Gio::MenuModel>(), Gtk::PopoverMenu::Flags::NESTED};
  Gtk::Paned split_{Gtk::Orientation::HORIZONTAL};
  Gtk::Box status_bar_{Gtk::Orientation::HORIZONTAL, 16};
  Gtk::Box status_left_{Gtk::Orientation::HORIZONTAL, 16};
  Gtk::Box status_centre_{Gtk::Orientation::HORIZONTAL, 16};
  Gtk::Box status_right_{Gtk::Orientation::HORIZONTAL, 16};
  Gtk::Label feedback_label_;
  Gtk::Box job_row_{Gtk::Orientation::HORIZONTAL, 6};
  Gtk::ProgressBar job_bar_;
  Gtk::Label job_label_;
  Gtk::Button job_cancel_{"Cancel"};
  Gtk::Label scale_label_;
  Gtk::Label product_label_;
  Gtk::Label position_label_;
  Gtk::Label elevation_label_;
  /// The title when no overlay file is open: the app and the catalog.
  std::string catalog_title_ = "Peregrine";
  std::string tooltip_;
  std::unique_ptr<JobDialog> job_dialog_;
  std::unique_ptr<DataSourcesWindow> data_sources_;
  std::unique_ptr<LayersPanel> layers_;
  std::unique_ptr<FindWindow> find_;
  std::unique_ptr<AddWebLayerWindow> add_web_layer_;
  std::unique_ptr<FeatureFormWindow> feature_form_;
  std::unique_ptr<AttributeTableWindow> attribute_table_;
  std::unique_ptr<LayerStyleWindow> layer_style_;
  std::unique_ptr<PropertiesWindow> properties_;
  std::unique_ptr<NewLayerWindow> new_layer_;
  std::unique_ptr<ProfileWindow> profile_;
  std::unique_ptr<OwnshipWindow> ownship_;
  std::unique_ptr<ItemInfoWindow> item_info_;
  /// By `fv::desk::HostOptionsKind`.
  std::array<std::unique_ptr<OptionsWindow>, 3> options_;
};

}  // namespace peregrine
