// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// package_icon.h — the art of a DeskKit icon that is a file inside an
/// installed package, the counterpart of `fileImage` in Toolbar.swift.
#pragma once

#include <gtkmm.h>

#include <string>

namespace peregrine {

/// A widget showing DeskKit's `icon`: the theme's symbolic icon for a name,
/// or the package's art for an absolute path. The caller manages it. Null
/// when there is no art, so a button shows its label instead.
Gtk::Widget* MakeIcon(const std::string& icon);

/// Package art 18 points high, keeping its aspect. SVG is drawn as a mask in
/// the widget's text colour, so it follows light and dark as the symbolic
/// icons do; PNG keeps its colours. PDF is not read.
class PackageIcon : public Gtk::Widget {
 public:
  static constexpr int kHeight = 18;

  /// @param path an absolute path for which `CanLoad` is true.
  explicit PackageIcon(const std::string& path);

  /// True when the file is an SVG or PNG that reads. Each file is read once
  /// per size, failures included.
  static bool CanLoad(const std::string& path);

 protected:
  Gtk::SizeRequestMode get_request_mode_vfunc() const override;
  void measure_vfunc(Gtk::Orientation orientation, int for_size, int& minimum, int& natural,
                     int& minimum_baseline, int& natural_baseline) const override;
  void snapshot_vfunc(const Glib::RefPtr<Gtk::Snapshot>& snapshot) override;

 private:
  std::string path_;
  int width_ = kHeight;
};

}  // namespace peregrine
