// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "ownship_window.h"

#include <algorithm>
#include <vector>

#include "dialogs.h"

namespace peregrine {

OwnshipWindow::OwnshipWindow(fv::desk::DeskHost& host, Gtk::Window& parent)
    : host_(host), rates_(Gtk::StringList::create(std::vector<Glib::ustring>())) {
  set_title("Ownship");
  set_transient_for(parent);
  set_default_size(420, -1);
  set_hide_on_close(true);

  for (Gtk::Label* label : {&status_, &source_, &time_, &position_, &altitude_, &heading_, &speed_}) {
    label->set_xalign(0);
    label->set_ellipsize(Pango::EllipsizeMode::END);
    label->add_css_class("numeric");
  }
  status_.add_css_class("heading");
  derived_.add_css_class("dim-label");
  derived_.add_css_class("caption");
  heading_row_.append(heading_);
  heading_row_.append(derived_);
  grid_.set_row_spacing(4);
  grid_.set_column_spacing(8);
  AddRow(0, "Mode:", status_);
  AddRow(1, "Source:", source_);
  AddRow(2, "Time:", time_);
  AddRow(3, "Position:", position_);
  AddRow(4, "Altitude:", altitude_);
  AddRow(5, "Heading:", heading_row_);
  AddRow(6, "Speed:", speed_);

  to_start_.set_icon_name("media-skip-backward-symbolic");
  to_start_.set_tooltip_text("Go to the start");
  to_start_.signal_clicked().connect([this] { host_.SeekReplay(panel_.start_s); });
  play_.signal_clicked().connect([this] { host_.SetReplayPlaying(!panel_.playing); });
  to_end_.set_icon_name("media-skip-forward-symbolic");
  to_end_.set_tooltip_text("Go to the end");
  to_end_.signal_clicked().connect([this] { host_.SeekReplay(panel_.end_s); });
  slider_.set_draw_value(false);
  slider_.set_hexpand(true);
  slider_.set_increments(1, 60);
  slider_.signal_value_changed().connect([this] {
    if (!loading_) host_.SeekReplay(slider_.get_value());
  });
  clock_.add_css_class("numeric");
  for (int i = 0; i < host_.OwnshipRateCount(); ++i) rates_->append(host_.OwnshipRateLabel(i));
  rate_.set_model(rates_);
  rate_.set_tooltip_text("Playback speed");
  rate_.property_selected().signal_changed().connect([this] {
    if (!loading_) host_.SetOwnshipRate(static_cast<int>(rate_.get_selected()));
  });
  for (Gtk::Widget* w : std::vector<Gtk::Widget*>{&to_start_, &play_, &to_end_, &slider_, &clock_, &rate_})
    time_row_.append(*w);

  box_.set_margin(12);
  box_.append(grid_);
  box_.append(time_row_);
  set_child(box_);
  CloseOnEscape(*this);
  Reload();
}

/// Adds a dim, right-aligned caption and its value to the read-outs.
void OwnshipWindow::AddRow(int row, const char* title, Gtk::Widget& value) {
  auto* caption = Gtk::make_managed<Gtk::Label>(title);
  caption->set_xalign(1);
  caption->add_css_class("dim-label");
  grid_.attach(*caption, 0, row);
  value.set_hexpand(true);
  grid_.attach(value, 1, row);
}

void OwnshipWindow::Reload() {
  loading_ = true;
  panel_ = host_.OwnshipPanel();
  status_.set_text(panel_.status);
  source_.set_text(panel_.source.empty() ? "\u2014" : panel_.source);
  time_.set_text(panel_.time);
  position_.set_text(panel_.position);
  altitude_.set_text(panel_.altitude);
  heading_.set_text(panel_.heading);
  derived_.set_visible(panel_.heading_derived);
  speed_.set_text(panel_.speed);

  time_row_.set_sensitive(panel_.clock_enabled);
  const bool playing = panel_.clock_enabled && panel_.playing;
  play_.set_icon_name(playing ? "media-playback-pause-symbolic" : "media-playback-start-symbolic");
  play_.set_tooltip_text(playing ? "Pause" : "Play");
  clock_.set_text(panel_.clock_text);
  if (panel_.clock_enabled) {
    slider_.set_range(panel_.start_s, std::max(panel_.end_s, panel_.start_s + 1));
    slider_.set_value(panel_.clock_s);
  }
  ShowRate();
  loading_ = false;
}

/// Selects the current speed. One that is not offered (set in a settings file)
/// gets a row of its own after the others: a GtkDropDown with nothing selected
/// reads "(None)". The host ignores a choice of that row.
void OwnshipWindow::ShowRate() {
  const guint offered = static_cast<guint>(host_.OwnshipRateCount());
  const bool extra = panel_.rate_index < 0;
  if (rates_->get_n_items() > offered && (!extra || rates_->get_string(offered).raw() != panel_.rate_label))
    rates_->remove(offered);
  if (extra && rates_->get_n_items() == offered) rates_->append(panel_.rate_label);
  const guint row = extra ? offered : static_cast<guint>(panel_.rate_index);
  if (rate_.get_selected() != row) rate_.set_selected(row);
}

std::string OwnshipWindow::rate_text() const {
  const guint row = rate_.get_selected();
  return row < rates_->get_n_items() ? rates_->get_string(row).raw() : std::string();
}

}  // namespace peregrine
