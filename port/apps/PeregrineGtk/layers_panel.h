// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// layers_panel.h — the layer manager docked in the map window, the counterpart of LayersPanel.swift.
#pragma once

#include <gtkmm.h>

#include <functional>
#include <set>
#include <string>
#include <vector>

#include "fv_desk_host.h"

namespace peregrine {

/// Two views of the overlay stack, switched at the top. Sources lists each
/// data source with its layers under it, and under a layer its style rules,
/// top-drawn first, then its overlay's sublayer tree (map coverage by type and
/// scale); Layers lists every layer in drawing order. Rows have a visibility check box (mixed on a source with some
/// layers shown), an icon, a name and, on layers that support it, an opacity
/// slider. Selecting a row makes its layer current; Move Up/Down and dragging
/// reorder sources, layers within a source, rules within a layer, or (in
/// Layers) any layer; sublayers stay in their overlay's order. A right
/// click shows the row's menu from DeskKit. Rows come from `DeskHost`'s snapshot.
/// The map window docks the panel at its right.
class LayersPanel : public Gtk::Box {
 public:
  /// `host` must outlive the panel; `execute` runs a menu's command.
  LayersPanel(fv::desk::DeskHost& host, std::function<void(const std::string&)> execute);
  ~LayersPanel() override;

  /// Re-reads both views; the selection is kept where it still exists, else
  /// the current layer's row is selected.
  void Reload();
  /// Moves layer `from` to `to` in drawing order and reloads; false when refused.
  bool Move(int from, int to);
  /// Moves the selected Sources row by `delta` (-1 up, +1 down) among its
  /// siblings: a source among sources, a layer within its source, a rule
  /// within its layer. False for a sublayer.
  bool MoveSelectedSourceRow(int delta);
  /// Shows or hides the layers of source `source` in the Sources view.
  void SetExpanded(int source, bool expanded);
  /// Shows or hides the rows under Sources row `index`; nothing without any.
  void SetRowExpanded(int index, bool expanded);
  /// Selects Sources row `index` and opens its menu at (`x`, `y`) in the list.
  void ShowMenuAt(int index, double x, double y);

  /// "sources" or "layers".
  void ShowView(const std::string& name) { views_.set_visible_child(name); }
  Gtk::ListBox& list() { return list_; }
  Gtk::ListBox& sources_list() { return sources_; }
  Gtk::ScrolledWindow& sources_scroll() { return sources_scroll_; }
  Gtk::PopoverMenu& menu() { return menu_; }
  Gtk::Button& up_button() { return up_; }
  Gtk::Button& down_button() { return down_; }
  /// The source and layer row (-1 for the source's own row) of Sources row
  /// `index`; a rule or sublayer row gives the layer it is under.
  std::pair<int, int> SourceEntry(int index) const;
  /// The rule Sources row `index` shows, -1 for any other row.
  int RuleEntry(int index) const;
  /// The sublayer Sources row `index` shows, -1 for any other row.
  int SublayerEntry(int index) const;

 private:
  /// What a Sources row shows: a source, one of its layers, or a rule or
  /// sublayer of that layer.
  struct Entry {
    int source = -1;
    int layer = -1;   ///< row in the layer snapshot; -1 for the source row
    int index = -1;   ///< the layer's place in its source
    int rule = -1;    ///< the layer's rule; -1 for any other row
    int sub = -1;     ///< the layer's sublayer; -1 for any other row
    std::string key;  ///< names a row with rows under it in `collapsed_`, and any sublayer
  };
  /// Which Sources row to select after a reload.
  struct Selection {
    std::string source;  ///< `SourceKey`
    int index = -1;      ///< a layer's place in the source; -1 for the source row
    int rule = -1;       ///< a rule of that layer; -1 for none
    std::string sub;     ///< a sublayer's `Entry::key`; empty for none
  };

  void ReloadLayers();
  void ReloadSources();
  void AddLayerEntries(const Entry& layer);
  Gtk::Widget* MakeLayerRow(int row, int drag_value, const std::string* key = nullptr);
  Gtk::Widget* MakeSourceRow(int source, int drag_value);
  Gtk::Widget* MakeRuleRow(int row, int rule, int drag_value);
  Gtk::Widget* MakeSublayerRow(int row, int sub, const std::string& key);
  Gtk::Widget* MakeExpander(const std::string& key, const char* what);
  void SetKeyExpanded(const std::string& key, bool expanded);
  /// The path, or the name of a source without one.
  std::string SourceKey(int source) const;
  bool MoveSourceRow(int from_entry, int to_entry);
  void UpdateButtons();
  void OnSelected();
  void OnSourceSelected();

  fv::desk::DeskHost& host_;
  std::function<void(const std::string&)> execute_;
  Gtk::StackSwitcher switcher_;
  Gtk::Stack views_;
  Gtk::ScrolledWindow scroll_;
  Gtk::ListBox list_;
  Gtk::ScrolledWindow sources_scroll_;
  Gtk::ListBox sources_;
  Gtk::PopoverMenu menu_;
  Glib::RefPtr<Gio::SimpleActionGroup> menu_actions_;
  Gtk::Box buttons_{Gtk::Orientation::HORIZONTAL, 6};
  Gtk::Button up_{"Move Up"};
  Gtk::Button down_{"Move Down"};
  std::vector<Entry> entries_;
  std::set<std::string> collapsed_;
  Selection selected_;
  /// Set while the lists are rebuilt, so the selection they restore is not a click.
  bool reloading_ = false;
};

}  // namespace peregrine
