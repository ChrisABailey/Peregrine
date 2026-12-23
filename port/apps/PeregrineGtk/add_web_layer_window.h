// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.
/// add_web_layer_window.h — Overlay ▸ Add Web Layer…, the counterpart of
/// AddWebLayerWindow.swift.
#pragma once

#include <gtkmm.h>

#include <string>

#include "fv_desk_host.h"

namespace peregrine {

/// A service URL, the layers it offers, and Add. Connect lists the layers on
/// the core's worker (`DeskHost::WebConnect`); the map window's tick calls
/// `Reload` when the listing finishes. Ticked layers open as read-only
/// feature overlays. Hiding the window stops a listing in progress.
class AddWebLayerWindow : public Gtk::Window {
 public:
  /// `host` must outlive the window.
  AddWebLayerWindow(fv::desk::DeskHost& host, Gtk::Window& parent);

  /// Re-reads the connection: its state, the layer rows and the status line.
  void Reload();
  /// Puts the cursor in the URL field with its text selected, after filling an
  /// empty field with the service added last.
  void FocusField();
  /// Lists the layers of the service in the URL field, as Connect does.
  void Connect();
  /// Opens the ticked layers and hides the window, or shows the error.
  void AddLayers();
  /// Ticks `row` alone and adds it, as a double-click does.
  void AddOnly(int row);

  Gtk::Entry& url_entry() { return url_; }
  Gtk::Button& connect_button() { return connect_; }
  Gtk::Button& add_button() { return add_; }
  Gtk::MenuButton& recent_button() { return recent_; }
  Gtk::ColumnView& view() { return view_; }
  /// The list's selection; its positions are the host's web layer rows.
  Glib::RefPtr<Gtk::SingleSelection> selection() { return selection_; }
  std::string status_text() const { return status_.get_text(); }
  std::string description_text() const { return description_.get_text(); }

 protected:
  void on_hide() override;

 private:
  /// The text columns, in order.
  enum class Field { kTitle, kGeometry, kId };

  void AddCheckColumn();
  void AddTextColumn(const char* title, int width, Field field);
  void ReloadRecent();
  /// Updates Add and the description from the ticks and the selection.
  void UpdateSelection();

  fv::desk::DeskHost& host_;
  Gtk::Box box_{Gtk::Orientation::VERTICAL, 8};
  Gtk::Entry url_;
  Gtk::MenuButton recent_;
  Gtk::Popover recent_popover_;
  Gtk::ListBox recent_list_;
  Gtk::Spinner spinner_;
  Gtk::Button connect_{"Connect"};
  Gtk::ScrolledWindow scroll_;
  Gtk::ColumnView view_;
  Glib::RefPtr<Gtk::StringList> rows_;
  Glib::RefPtr<Gtk::SingleSelection> selection_;
  Gtk::Label description_;
  Gtk::Label status_;
  Gtk::Button close_{"Close"};
  Gtk::Button add_{"Add"};
  /// Set while a check button is given its value, so that is not taken as a click.
  bool loading_ = false;
};

}  // namespace peregrine
