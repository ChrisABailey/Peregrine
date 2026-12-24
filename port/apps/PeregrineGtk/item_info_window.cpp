// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "item_info_window.h"

#include <utility>
#include <vector>

#include "dialogs.h"

namespace peregrine {

ItemInfoWindow::ItemInfoWindow(fv::desk::DeskHost& host, Gtk::Window& parent) : host_(host) {
  set_transient_for(parent);
  set_default_size(420, 380);
  set_hide_on_close(true);
  grid_.set_row_spacing(4);
  grid_.set_column_spacing(12);
  grid_.set_margin(12);
  grid_.set_valign(Gtk::Align::START);
  scroll_.set_child(grid_);
  scroll_.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
  scroll_.set_size_request(300, 200);
  scroll_.set_focusable(true);
  set_child(scroll_);
  CloseOnEscape(*this);
  Reload();
}

void ItemInfoWindow::Reload() {
  set_title("Info \u2014 " + host_.ItemInfoTitle());
  // Focus on a selectable label would select its whole text.
  set_focus(scroll_);
  std::vector<SheetRow> rows;
  for (int i = 0; i < host_.ItemInfoCount(); ++i)
    rows.push_back({host_.ItemInfoSection(i), host_.ItemInfoKey(i), host_.ItemInfoValue(i)});
  FillSheet(grid_, rows);
  scroll_.get_vadjustment()->set_value(0);
}

}  // namespace peregrine
