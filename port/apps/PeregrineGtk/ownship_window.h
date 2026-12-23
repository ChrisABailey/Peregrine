// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// ownship_window.h — View ▸ Ownship…, the counterpart of OwnshipWindow.swift.
#pragma once

#include <gtkmm.h>

#include <string>

#include "fv_desk_host.h"

namespace peregrine {

/// The ownship's read-outs and the replay clock's time row. Everything shown
/// comes formatted from `DeskHost::OwnshipPanel`; the map window's tick calls
/// `Reload` when it changes.
class OwnshipWindow : public Gtk::Window {
 public:
  /// `host` must outlive the window.
  OwnshipWindow(fv::desk::DeskHost& host, Gtk::Window& parent);

  /// Re-reads the panel from the host and updates every control.
  void Reload();

  Gtk::Button& start_button() { return to_start_; }
  Gtk::Button& play_button() { return play_; }
  Gtk::Button& end_button() { return to_end_; }
  Gtk::Scale& slider() { return slider_; }
  Gtk::DropDown& rate() { return rate_; }
  /// The speed the drop-down shows.
  std::string rate_text() const;
  std::string status_text() const { return status_.get_text(); }
  std::string source_text() const { return source_.get_text(); }
  std::string position_text() const { return position_.get_text(); }
  std::string clock_text() const { return clock_.get_text(); }
  bool heading_marked_derived() const { return derived_.get_visible(); }

 private:
  void AddRow(int row, const char* title, Gtk::Widget& value);
  void ShowRate();

  fv::desk::DeskHost& host_;
  fv::desk::HostOwnshipPanel panel_;
  Gtk::Box box_{Gtk::Orientation::VERTICAL, 12};
  Gtk::Grid grid_;
  Gtk::Label status_;
  Gtk::Label source_;
  Gtk::Label time_;
  Gtk::Label position_;
  Gtk::Label altitude_;
  Gtk::Box heading_row_{Gtk::Orientation::HORIZONTAL, 6};
  Gtk::Label heading_;
  Gtk::Label derived_{"derived"};
  Gtk::Label speed_;
  Gtk::Box time_row_{Gtk::Orientation::HORIZONTAL, 6};
  Gtk::Button to_start_;
  Gtk::Button play_;
  Gtk::Button to_end_;
  Gtk::Scale slider_{Gtk::Orientation::HORIZONTAL};
  Gtk::Label clock_;
  Glib::RefPtr<Gtk::StringList> rates_;
  Gtk::DropDown rate_;
  /// Set while the slider and drop-down are given their values, so that is
  /// not taken as a seek or a choice.
  bool loading_ = false;
};

}  // namespace peregrine
