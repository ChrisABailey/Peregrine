// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// item_info_window.h — Get Info, the counterpart of ItemInfoWindow.swift.
#pragma once

#include <gtkmm.h>

#include "fv_desk_host.h"

namespace peregrine {

/// The sheet the map menu's Get Info last asked for (`DeskHost::ItemInfo*`),
/// read-only: a heading per section, then its keys and selectable values.
class ItemInfoWindow : public Gtk::Window {
 public:
  /// `host` must outlive the window.
  ItemInfoWindow(fv::desk::DeskHost& host, Gtk::Window& parent);

  /// Re-reads the title and rows from the host and scrolls to the top.
  void Reload();

  Gtk::Grid& grid() { return grid_; }
  Gtk::ScrolledWindow& scroll() { return scroll_; }

 private:
  fv::desk::DeskHost& host_;
  Gtk::ScrolledWindow scroll_;
  Gtk::Grid grid_;
};

}  // namespace peregrine
