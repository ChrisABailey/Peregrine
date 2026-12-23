// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.
#include "add_web_layer_window.h"

#include <vector>

#include "dialogs.h"

namespace peregrine {

AddWebLayerWindow::AddWebLayerWindow(fv::desk::DeskHost& host, Gtk::Window& parent)
    : host_(host),
      rows_(Gtk::StringList::create(std::vector<Glib::ustring>())),
      selection_(Gtk::SingleSelection::create(rows_)) {
  set_title("Add Web Layer");
  set_transient_for(parent);
  set_default_size(640, 420);
  set_size_request(460, 300);
  set_hide_on_close(true);

  url_.set_placeholder_text("OGC API – Features or Esri FeatureServer / MapServer URL");
  url_.set_hexpand(true);
  url_.signal_activate().connect([this] {
    if (connect_.get_sensitive()) Connect();
  });
  recent_list_.set_selection_mode(Gtk::SelectionMode::NONE);
  recent_list_.signal_row_activated().connect([this](Gtk::ListBoxRow* r) {
    if (auto* label = dynamic_cast<Gtk::Label*>(r->get_child())) url_.set_text(label->get_text());
    recent_popover_.popdown();
    url_.grab_focus();
  });
  recent_popover_.set_child(recent_list_);
  recent_.set_icon_name("pan-down-symbolic");
  recent_.set_tooltip_text("Services added before");
  recent_.set_popover(recent_popover_);
  connect_.signal_clicked().connect([this] { Connect(); });
  auto* url_row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 6);
  for (Gtk::Widget* w : std::vector<Gtk::Widget*>{&url_, &recent_, &spinner_, &connect_})
    url_row->append(*w);

  selection_->set_autoselect(false);
  selection_->set_can_unselect(true);
  selection_->property_selected().signal_changed().connect([this] { UpdateSelection(); });
  view_.set_model(selection_);
  view_.add_css_class("data-table");
  view_.signal_activate().connect([this](guint row) { AddOnly(static_cast<int>(row)); });
  AddCheckColumn();
  AddTextColumn("Layer", 300, Field::kTitle);
  AddTextColumn("Geometry", 100, Field::kGeometry);
  AddTextColumn("Id", 120, Field::kId);
  scroll_.set_child(view_);
  scroll_.set_vexpand(true);
  scroll_.set_has_frame(true);

  description_.add_css_class("dim-label");
  description_.set_wrap(true);
  description_.set_lines(3);
  description_.set_ellipsize(Pango::EllipsizeMode::END);
  description_.set_xalign(0);
  status_.add_css_class("dim-label");
  status_.set_ellipsize(Pango::EllipsizeMode::END);
  status_.set_xalign(0);
  status_.set_hexpand(true);
  close_.signal_clicked().connect([this] { close(); });
  add_.add_css_class("suggested-action");
  add_.signal_clicked().connect([this] { AddLayers(); });

  box_.set_margin_top(12);
  box_.set_margin_bottom(12);
  box_.set_margin_start(16);
  box_.set_margin_end(16);
  box_.append(*url_row);
  box_.append(scroll_);
  box_.append(description_);
  box_.append(*ButtonRow({&status_}, {&close_, &add_}));
  set_child(box_);
  set_default_widget(add_);
  CloseOnEscape(*this);
  ReloadRecent();
  Reload();
}

/// The column of check boxes that tick a layer for Add.
void AddWebLayerWindow::AddCheckColumn() {
  auto factory = Gtk::SignalListItemFactory::create();
  factory->signal_setup().connect([this](const Glib::RefPtr<Gtk::ListItem>& item) {
    auto* check = Gtk::make_managed<Gtk::CheckButton>();
    // The cell owns the check button, so the bare pointer outlives the handler.
    Gtk::ListItem* cell = item.get();
    check->signal_toggled().connect([this, cell, check] {
      if (loading_) return;
      host_.SetWebLayerChosen(static_cast<int>(cell->get_position()), check->get_active());
      UpdateSelection();
    });
    item->set_child(*check);
  });
  factory->signal_bind().connect([this](const Glib::RefPtr<Gtk::ListItem>& item) {
    auto* check = dynamic_cast<Gtk::CheckButton*>(item->get_child());
    if (check == nullptr) return;
    loading_ = true;
    check->set_active(host_.WebLayerChosen(static_cast<int>(item->get_position())));
    loading_ = false;
  });
  auto column = Gtk::ColumnViewColumn::create("", factory);
  column->set_fixed_width(40);
  view_.append_column(column);
}

void AddWebLayerWindow::AddTextColumn(const char* title, int width, Field field) {
  auto factory = Gtk::SignalListItemFactory::create();
  factory->signal_setup().connect([](const Glib::RefPtr<Gtk::ListItem>& item) {
    auto* label = Gtk::make_managed<Gtk::Label>();
    label->set_xalign(0);
    label->set_ellipsize(Pango::EllipsizeMode::END);
    item->set_child(*label);
  });
  factory->signal_bind().connect([this, field](const Glib::RefPtr<Gtk::ListItem>& item) {
    auto* label = dynamic_cast<Gtk::Label*>(item->get_child());
    if (label == nullptr) return;
    const int row = static_cast<int>(item->get_position());
    switch (field) {
      case Field::kTitle: label->set_text(host_.WebLayerTitle(row)); break;
      case Field::kGeometry: label->set_text(host_.WebLayerGeometry(row)); break;
      case Field::kId: label->set_text(host_.WebLayerId(row)); break;
    }
  });
  auto column = Gtk::ColumnViewColumn::create(title, factory);
  column->set_fixed_width(width);
  column->set_resizable(true);
  if (field == Field::kTitle) column->set_expand(true);
  view_.append_column(column);
}

/// Lists the remembered services, most recent first.
void AddWebLayerWindow::ReloadRecent() {
  while (Gtk::Widget* child = recent_list_.get_first_child()) recent_list_.remove(*child);
  const int n = host_.WebRecentCount();
  for (int i = 0; i < n; ++i) {
    auto* label = Gtk::make_managed<Gtk::Label>(host_.WebRecentUrl(i));
    label->set_xalign(0);
    recent_list_.append(*label);
  }
  recent_.set_sensitive(n > 0);
  if (n > 0 && url_.get_text().empty()) url_.set_text(host_.WebRecentUrl(0));
}

void AddWebLayerWindow::FocusField() {
  ReloadRecent();
  url_.grab_focus();
  url_.select_region(0, -1);
}

void AddWebLayerWindow::Reload() {
  const bool connecting = host_.WebState() == 1;
  spinner_.set_spinning(connecting);
  connect_.set_sensitive(!connecting);
  status_.set_text(host_.WebStatus());
  selection_->unselect_all();
  rows_->splice(0, rows_->get_n_items(),
                std::vector<Glib::ustring>(static_cast<size_t>(host_.WebLayerCount())));
  UpdateSelection();
}

void AddWebLayerWindow::UpdateSelection() {
  bool any = false;
  for (int i = 0; i < host_.WebLayerCount(); ++i) any |= host_.WebLayerChosen(i);
  add_.set_sensitive(any);
  const guint row = selection_->get_selected();
  description_.set_text(row == GTK_INVALID_LIST_POSITION
                            ? std::string()
                            : host_.WebLayerDescription(static_cast<int>(row)));
}

void AddWebLayerWindow::Connect() {
  const std::string error = host_.WebConnect(url_.get_text());
  Reload();
  if (!error.empty()) status_.set_text(error);
}

void AddWebLayerWindow::AddLayers() {
  const std::string error = host_.AddWebLayers();
  if (error.empty()) {
    close();
    return;
  }
  status_.set_text(error);
  ReloadRecent();
}

void AddWebLayerWindow::AddOnly(int row) {
  if (row < 0 || row >= host_.WebLayerCount()) return;
  for (int i = 0; i < host_.WebLayerCount(); ++i) host_.SetWebLayerChosen(i, i == row);
  AddLayers();
}

void AddWebLayerWindow::on_hide() {
  Gtk::Window::on_hide();
  host_.WebCancel();
}

}  // namespace peregrine
