// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "package_icon.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <utility>

#include "main_menu.h"

namespace peregrine {
namespace {

std::string Extension(const std::string& path) {
  std::string ext = std::filesystem::path(path).extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return ext;
}

/// The art at `path` rendered `height` pixels high, or null when it does not read.
Glib::RefPtr<Gdk::Texture> LoadArt(const std::string& path, int height) {
  static std::map<std::pair<std::string, int>, Glib::RefPtr<Gdk::Texture>> cache;
  const auto key = std::make_pair(path, height);
  const auto it = cache.find(key);
  if (it != cache.end()) return it->second;
  Glib::RefPtr<Gdk::Texture> texture;
  const std::string ext = Extension(path);
  if (ext == ".svg" || ext == ".png") {
    try {
      texture = Gdk::Texture::create_for_pixbuf(
          Gdk::Pixbuf::create_from_file(path, -1, height, true));
    } catch (const Glib::Error&) {
      // Recorded as null: the caller shows the label.
    }
  }
  cache[key] = texture;
  return texture;
}

}  // namespace

PackageIcon::PackageIcon(const std::string& path) : path_(path) {
  set_halign(Gtk::Align::CENTER);
  set_valign(Gtk::Align::CENTER);
  if (const auto art = LoadArt(path_, kHeight)) width_ = std::max(1, art->get_width());
}

bool PackageIcon::CanLoad(const std::string& path) { return LoadArt(path, kHeight) != nullptr; }

Gtk::SizeRequestMode PackageIcon::get_request_mode_vfunc() const {
  return Gtk::SizeRequestMode::CONSTANT_SIZE;
}

void PackageIcon::measure_vfunc(Gtk::Orientation orientation, int, int& minimum, int& natural,
                                int& minimum_baseline, int& natural_baseline) const {
  minimum = natural = orientation == Gtk::Orientation::HORIZONTAL ? width_ : kHeight;
  minimum_baseline = natural_baseline = -1;
}

void PackageIcon::snapshot_vfunc(const Glib::RefPtr<Gtk::Snapshot>& snapshot) {
  const auto art = LoadArt(path_, kHeight * get_scale_factor());
  if (!art) return;
  const graphene_rect_t bounds = GRAPHENE_RECT_INIT(
      0.f, 0.f, static_cast<float>(get_width()), static_cast<float>(get_height()));
  GtkSnapshot* s = snapshot->gobj();
  if (Extension(path_) == ".png") {
    gtk_snapshot_append_texture(s, art->gobj(), &bounds);
    return;
  }
  GdkRGBA color;
  gtk_widget_get_color(gobj(), &color);
  gtk_snapshot_push_mask(s, GSK_MASK_MODE_ALPHA);
  gtk_snapshot_append_texture(s, art->gobj(), &bounds);
  gtk_snapshot_pop(s);
  gtk_snapshot_append_color(s, &color, &bounds);
  gtk_snapshot_pop(s);
}

Gtk::Widget* MakeIcon(const std::string& icon) {
  if (!icon.empty() && icon.front() == '/')
    return PackageIcon::CanLoad(icon) ? Gtk::make_managed<PackageIcon>(icon) : nullptr;
  const std::string name = IconNameFor(icon);
  if (name.empty() ||
      !Gtk::IconTheme::get_for_display(Gdk::Display::get_default())->has_icon(name))
    return nullptr;
  auto* image = Gtk::make_managed<Gtk::Image>();
  image->set_from_icon_name(name);
  return image;
}

}  // namespace peregrine
