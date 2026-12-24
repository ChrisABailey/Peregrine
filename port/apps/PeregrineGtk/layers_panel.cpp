// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "layers_panel.h"

#include <algorithm>
#include <string>
#include <utility>

#include "main_menu.h"
#include "package_icon.h"

namespace peregrine {

namespace {

/// Indents of the rows under a source, in pixels: a layer, and the rules and
/// top sublayers under it. A row's expander takes `kExpanderWidth` of its indent.
constexpr int kLayerIndent = 36;
constexpr int kChildIndent = 52;
constexpr int kSublayerStep = 16;
constexpr int kExpanderWidth = 20;  // the 16 px button and the space after it
constexpr int kRowSpacing = 4;

/// A drag payload carrying `value`, a row or entry index.
Glib::RefPtr<Gdk::ContentProvider> IntPayload(int value) {
  GValue v = G_VALUE_INIT;
  g_value_init(&v, G_TYPE_INT);
  g_value_set_int(&v, value);
  GdkContentProvider* provider = gdk_content_provider_new_for_value(&v);
  g_value_unset(&v);
  return Glib::wrap(provider);
}

/// Makes `widget` a drag source of `value`.
void AddDrag(Gtk::Widget& widget, int value) {
  auto drag = Gtk::DragSource::create();
  drag->set_actions(Gdk::DragAction::MOVE);
  drag->signal_prepare().connect([value](double, double) { return IntPayload(value); }, false);
  widget.add_controller(drag);
}

/// The row a drop at `y` lands before: the one under it, or the next one when
/// in its lower half; `count` past the last row.
int DropSlot(Gtk::ListBox& list, double y, int count) {
  Gtk::ListBoxRow* target = list.get_row_at_y(static_cast<int>(y));
  if (!target) return count;
  int slot = target->get_index();
  const double top = target->get_allocation().get_y();
  if (y > top + target->get_height() / 2.0) ++slot;
  return slot;
}

/// A dimmed label after a row's name.
Gtk::Label* DimLabel(const std::string& text) {
  auto* label = Gtk::make_managed<Gtk::Label>(text);
  label->add_css_class("dim-label");
  return label;
}

void SetMargins(Gtk::Widget& w, int margin) {
  w.set_margin_top(margin);
  w.set_margin_bottom(margin);
  w.set_margin_start(margin);
  w.set_margin_end(margin);
}

}  // namespace

LayersPanel::LayersPanel(fv::desk::DeskHost& host, std::function<void(const std::string&)> execute)
    : Gtk::Box(Gtk::Orientation::VERTICAL, 8), host_(host), execute_(std::move(execute)) {
  set_size_request(300, -1);

  // Layers: the drawing order. A row dropped on another lands above it, or
  // below it in its lower half.
  list_.set_selection_mode(Gtk::SelectionMode::SINGLE);
  list_.add_css_class("layer-tree");
  list_.signal_selected_rows_changed().connect([this] { OnSelected(); });
  scroll_.set_child(list_);
  scroll_.set_has_frame(true);
  scroll_.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
  auto drop = Gtk::DropTarget::create(G_TYPE_INT, Gdk::DragAction::MOVE);
  drop->signal_drop().connect(
      [this](const Glib::ValueBase& value, double, double y) {
        if (!G_VALUE_HOLDS_INT(value.gobj())) return false;
        const int from = g_value_get_int(value.gobj());
        const int slot = DropSlot(list_, y, host_.LayerCount());
        const int to = from < slot ? slot - 1 : slot;
        if (to == from || to < 0 || to >= host_.LayerCount()) return false;
        return Move(from, to);
      },
      false);
  list_.add_controller(drop);

  // Sources: a source dropped on a source, a layer on a layer of its own source,
  // or a rule on a rule of its own layer.
  sources_.set_selection_mode(Gtk::SelectionMode::SINGLE);
  sources_.add_css_class("layer-tree");
  sources_.signal_selected_rows_changed().connect([this] { OnSourceSelected(); });
  sources_scroll_.set_child(sources_);
  sources_scroll_.set_has_frame(true);
  sources_scroll_.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::AUTOMATIC);
  auto source_drop = Gtk::DropTarget::create(G_TYPE_INT, Gdk::DragAction::MOVE);
  source_drop->signal_drop().connect(
      [this](const Glib::ValueBase& value, double, double y) {
        if (!G_VALUE_HOLDS_INT(value.gobj())) return false;
        const int from = g_value_get_int(value.gobj());
        Gtk::ListBoxRow* target = sources_.get_row_at_y(static_cast<int>(y));
        return target != nullptr && MoveSourceRow(from, target->get_index());
      },
      false);
  sources_.add_controller(source_drop);
  auto right_click = Gtk::GestureClick::create();
  right_click->set_button(GDK_BUTTON_SECONDARY);
  right_click->signal_pressed().connect([this](int, double x, double y) {
    if (Gtk::ListBoxRow* row = sources_.get_row_at_y(static_cast<int>(y))) ShowMenuAt(row->get_index(), x, y);
  });
  sources_.add_controller(right_click);

  views_.add(sources_scroll_, "sources", "Sources");
  views_.add(scroll_, "layers", "Layers");
  views_.set_vexpand(true);
  views_.property_visible_child_name().signal_changed().connect([this] { UpdateButtons(); });
  switcher_.set_stack(views_);
  switcher_.set_halign(Gtk::Align::CENTER);

  // The menu is parented to the panel, which does not lay out popovers.
  menu_.set_has_arrow(false);
  menu_.set_halign(Gtk::Align::START);
  menu_.set_parent(*this);

  up_.signal_clicked().connect([this] {
    if (views_.get_visible_child_name() == "sources") {
      MoveSelectedSourceRow(-1);
      return;
    }
    const Gtk::ListBoxRow* row = list_.get_selected_row();
    if (row && row->get_index() > 0) Move(row->get_index(), row->get_index() - 1);
  });
  down_.signal_clicked().connect([this] {
    if (views_.get_visible_child_name() == "sources") {
      MoveSelectedSourceRow(+1);
      return;
    }
    const Gtk::ListBoxRow* row = list_.get_selected_row();
    if (row) Move(row->get_index(), row->get_index() + 1);
  });
  buttons_.append(up_);
  buttons_.append(down_);

  SetMargins(*this, 8);
  append(switcher_);
  append(views_);
  append(buttons_);
  Reload();
}

LayersPanel::~LayersPanel() { menu_.unparent(); }

void LayersPanel::Reload() {
  reloading_ = true;
  ReloadLayers();
  ReloadSources();
  reloading_ = false;
  UpdateButtons();
}

void LayersPanel::ReloadLayers() {
  while (Gtk::Widget* row = list_.get_first_child()) list_.remove(*row);
  const int count = host_.LayerCount();
  int current = -1;
  for (int i = 0; i < count; ++i) {
    list_.append(*MakeLayerRow(i, i));
    if (host_.LayerCurrent(i)) current = i;
  }
  if (current >= 0) list_.select_row(*list_.get_row_at_index(current));
  else list_.unselect_all();
}

void LayersPanel::ReloadSources() {
  while (Gtk::Widget* row = sources_.get_first_child()) sources_.remove(*row);
  entries_.clear();
  for (int s = 0; s < host_.SourceCount(); ++s) {
    const std::string key = SourceKey(s);
    entries_.push_back({s, -1, -1, -1, -1, key});
    sources_.append(*MakeSourceRow(s, static_cast<int>(entries_.size()) - 1));
    if (collapsed_.count(key)) continue;
    for (int i = 0; i < host_.SourceLayerCount(s); ++i)
      AddLayerEntries({s, host_.SourceLayerRow(s, i), i, -1, -1, key + "|" + std::to_string(i)});
  }

  // The kept row, else the layer it was under, else the current rule, layer or source.
  int keep = -1, keep_layer = -1, current = -1;
  const int current_rule = host_.CurrentRule();
  for (int at = 0; at < static_cast<int>(entries_.size()); ++at) {
    const Entry& e = entries_[at];
    if (SourceKey(e.source) == selected_.source && e.index == selected_.index) {
      if (e.rule < 0 && e.sub < 0) keep_layer = at;
      if (e.rule == selected_.rule && (e.sub < 0 ? selected_.sub.empty() : e.key == selected_.sub)) keep = at;
    }
    if (e.layer < 0) {
      if (host_.SourceCurrent(e.source) && collapsed_.count(e.key)) current = at;
    } else if (e.sub < 0 && host_.LayerCurrent(e.layer) && (e.rule < 0 || e.rule == current_rule)) {
      current = at;
    }
  }
  const int select = keep >= 0 ? keep : keep_layer >= 0 ? keep_layer : current;
  if (select >= 0) sources_.select_row(*sources_.get_row_at_index(select));
  else sources_.unselect_all();
}

/// Lists a layer in the Sources view and, unless collapsed, its rules and then
/// its sublayer tree. `layer` is the layer's own entry.
void LayersPanel::AddLayerEntries(const Entry& layer) {
  const int row = layer.layer;
  const int rules = host_.RuleCount(row), subs = host_.SublayerCount(row);
  entries_.push_back(layer);
  sources_.append(*MakeLayerRow(row, static_cast<int>(entries_.size()) - 1, &layer.key));
  if (rules + subs == 0 || collapsed_.count(layer.key)) return;
  for (int r = 0; r < rules; ++r) {
    entries_.push_back({layer.source, row, layer.index, r, -1, std::string()});
    sources_.append(*MakeRuleRow(row, r, static_cast<int>(entries_.size()) - 1));
  }
  // Depth first: a row's key is its label path, and the rows under a collapsed one are skipped.
  std::vector<std::string> path;
  int hidden_below = -1;
  for (int i = 0; i < subs; ++i) {
    const int depth = std::clamp(host_.SublayerDepth(row, i), 0, static_cast<int>(path.size()));
    path.resize(static_cast<size_t>(depth));
    const std::string key = (path.empty() ? layer.key + "|sub" : path.back()) + "|" + host_.SublayerLabel(row, i);
    path.push_back(key);
    if (hidden_below >= 0 && depth > hidden_below) continue;
    hidden_below = collapsed_.count(key) ? depth : -1;
    entries_.push_back({layer.source, row, layer.index, -1, i, key});
    sources_.append(*MakeSublayerRow(row, i, key));
  }
}

std::string LayersPanel::SourceKey(int source) const {
  const std::string path = host_.SourcePath(source);
  return path.empty() ? host_.SourceName(source) : path;
}

std::pair<int, int> LayersPanel::SourceEntry(int index) const {
  if (index < 0 || index >= static_cast<int>(entries_.size())) return {-1, -1};
  return {entries_[index].source, entries_[index].layer};
}

int LayersPanel::RuleEntry(int index) const {
  return index < 0 || index >= static_cast<int>(entries_.size()) ? -1 : entries_[index].rule;
}

int LayersPanel::SublayerEntry(int index) const {
  return index < 0 || index >= static_cast<int>(entries_.size()) ? -1 : entries_[index].sub;
}

/// One layer: visibility, icon and name (bold when current, a bullet when
/// unsaved), and an opacity slider where the layer has one. In the Sources view
/// `key` is the layer's disclosure key: the row is indented under its source,
/// with an expander when it has rules or sublayers.
Gtk::Widget* LayersPanel::MakeLayerRow(int row, int drag_value, const std::string* key) {
  auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, kRowSpacing);
  if (key) {
    const bool expands = host_.RuleCount(row) + host_.SublayerCount(row) > 0;
    box->set_margin_start(expands ? kLayerIndent - kExpanderWidth : kLayerIndent);
    if (expands) box->append(*MakeExpander(*key, "rules and sublayers"));
  }
  auto* visible = Gtk::make_managed<Gtk::CheckButton>();
  visible->set_active(host_.LayerVisible(row));
  visible->set_tooltip_text("Show or hide");
  visible->signal_toggled().connect([this, row, visible] {
    host_.SetLayerVisible(row, visible->get_active());
    // The source's check box follows its layers.
    Glib::signal_idle().connect_once(sigc::mem_fun(*this, &LayersPanel::Reload));
  });
  box->append(*visible);

  if (Gtk::Widget* icon = MakeIcon(host_.LayerIcon(row))) box->append(*icon);
  auto* name = Gtk::make_managed<Gtk::Label>(host_.LayerName(row) + (host_.LayerDirty(row) ? " •" : ""));
  name->set_xalign(0);
  name->set_hexpand(true);
  name->set_ellipsize(Pango::EllipsizeMode::END);
  name->set_tooltip_text(host_.LayerTypeName(row));
  if (host_.LayerCurrent(row)) name->add_css_class("heading");
  box->append(*name);

  if (host_.LayerHasOpacity(row)) {
    auto* opacity = Gtk::make_managed<Gtk::Scale>(Gtk::Orientation::HORIZONTAL);
    opacity->set_range(0, 100);
    opacity->set_increments(1, 10);
    opacity->set_draw_value(false);
    opacity->set_size_request(110, -1);
    opacity->set_value(host_.LayerOpacity(row));
    opacity->set_tooltip_text("Opacity " + std::to_string(host_.LayerOpacity(row)) + "%");
    opacity->signal_value_changed().connect([this, row, opacity] {
      const int percent = static_cast<int>(opacity->get_value() + 0.5);
      host_.SetLayerOpacity(row, percent);
      opacity->set_tooltip_text("Opacity " + std::to_string(percent) + "%");
    });
    box->append(*opacity);
  }
  AddDrag(*box, drag_value);
  return box;
}

/// One source: an expander, a check box that is mixed while only some of its
/// layers are shown, its icon and its name.
Gtk::Widget* LayersPanel::MakeSourceRow(int source, int drag_value) {
  auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, kRowSpacing);
  const std::string key = SourceKey(source);
  box->append(*MakeExpander(key, "layers"));

  auto* visible = Gtk::make_managed<Gtk::CheckButton>();
  const int shown = host_.SourceShown(source);
  visible->set_active(shown == 2);
  visible->set_inconsistent(shown == 1);
  visible->set_tooltip_text("Show or hide every layer");
  visible->signal_toggled().connect([this, source, visible] {
    if (reloading_) return;
    host_.SetSourceVisible(source, visible->get_active());
    Glib::signal_idle().connect_once(sigc::mem_fun(*this, &LayersPanel::Reload));
  });
  box->append(*visible);

  if (Gtk::Widget* icon = MakeIcon(host_.SourceIcon(source))) box->append(*icon);
  auto* name = Gtk::make_managed<Gtk::Label>(host_.SourceName(source) + (host_.SourceDirty(source) ? " •" : ""));
  name->set_xalign(0);
  name->set_hexpand(true);
  name->set_ellipsize(Pango::EllipsizeMode::MIDDLE);
  const std::string path = host_.SourcePath(source);
  name->set_tooltip_text(path.empty() ? host_.SourceTypeName(source) : path);
  box->append(*name);
  const int layers = host_.SourceLayerCount(source);
  if (layers > 1) box->append(*DimLabel(std::to_string(layers) + " layers"));
  AddDrag(*box, drag_value);
  return box;
}

/// A style rule: its check box, its name (bold when current) with its filter
/// as the tool tip, and its type.
Gtk::Widget* LayersPanel::MakeRuleRow(int row, int rule, int drag_value) {
  auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, kRowSpacing);
  box->set_margin_start(kChildIndent);
  auto* visible = Gtk::make_managed<Gtk::CheckButton>();
  visible->set_active(host_.RuleShown(row, rule));
  visible->set_tooltip_text("Show or hide this rule");
  visible->signal_toggled().connect([this, row, rule, visible] {
    if (!host_.SetRuleShown(row, rule, visible->get_active()).empty()) error_bell();
    Glib::signal_idle().connect_once(sigc::mem_fun(*this, &LayersPanel::Reload));
  });
  box->append(*visible);

  const std::string filter = host_.RuleFilter(row, rule);
  auto* name = Gtk::make_managed<Gtk::Label>(host_.RuleName(row, rule));
  name->set_xalign(0);
  name->set_ellipsize(Pango::EllipsizeMode::END);
  name->set_hexpand(true);
  name->set_tooltip_text(filter.empty() ? "Every feature" : filter);
  if (host_.LayerCurrent(row) && host_.CurrentRule() == rule) name->add_css_class("heading");
  box->append(*name);
  box->append(*DimLabel(host_.RuleType(row, rule) + (filter.empty() ? "" : " • filtered")));
  AddDrag(*box, drag_value);
  return box;
}

/// A row of a layer's sublayer tree, indented by its depth: an expander when
/// rows are under it, a check box that is mixed while only some of them show,
/// its label and its detail.
Gtk::Widget* LayersPanel::MakeSublayerRow(int row, int sub, const std::string& key) {
  auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, kRowSpacing);
  const bool parent = host_.SublayerHasChildren(row, sub);
  const int indent = kChildIndent + kSublayerStep * host_.SublayerDepth(row, sub);
  box->set_margin_start(parent ? indent - kExpanderWidth : indent);
  if (parent) box->append(*MakeExpander(key, "sublayers"));

  auto* visible = Gtk::make_managed<Gtk::CheckButton>();
  const int shown = host_.SublayerShown(row, sub);
  visible->set_active(shown == 2);
  visible->set_inconsistent(shown == 1);
  visible->set_tooltip_text(parent ? "Show or hide everything under this row" : "Show or hide");
  // A mixed or hidden row shows everything under it.
  visible->signal_toggled().connect([this, row, sub, shown] {
    if (!host_.SetSublayerShown(row, sub, shown != 2).empty()) error_bell();
    Glib::signal_idle().connect_once(sigc::mem_fun(*this, &LayersPanel::Reload));
  });
  box->append(*visible);

  const std::string label = host_.SublayerLabel(row, sub), detail = host_.SublayerDetail(row, sub);
  auto* name = Gtk::make_managed<Gtk::Label>(label);
  name->set_xalign(0);
  name->set_ellipsize(Pango::EllipsizeMode::END);
  name->set_hexpand(true);
  name->set_tooltip_text(label);
  box->append(*name);
  if (!detail.empty()) box->append(*DimLabel(detail));
  return box;
}

/// The disclosure button of the row named `key`; `what` is under it.
Gtk::Widget* LayersPanel::MakeExpander(const std::string& key, const char* what) {
  const bool expanded = collapsed_.count(key) == 0;
  auto* expander = Gtk::make_managed<Gtk::Button>();
  expander->set_icon_name(expanded ? "pan-down-symbolic" : "pan-end-symbolic");
  expander->add_css_class("flat");
  expander->add_css_class("expander");
  expander->set_valign(Gtk::Align::CENTER);
  expander->set_tooltip_text(std::string(expanded ? "Hide " : "Show ") + what);
  expander->signal_clicked().connect([this, key, expanded] {
    // Tracked, so a window destroyed before the idle runs is not touched.
    Glib::signal_idle().connect_once(
        sigc::track_obj([this, key, expanded] { SetKeyExpanded(key, !expanded); }, *this));
  });
  return expander;
}

void LayersPanel::SetExpanded(int source, bool expanded) { SetKeyExpanded(SourceKey(source), expanded); }

void LayersPanel::SetRowExpanded(int index, bool expanded) {
  if (index < 0 || index >= static_cast<int>(entries_.size())) return;
  const Entry& e = entries_[index];
  if (!e.key.empty()) SetKeyExpanded(std::string(e.key), expanded);
}

/// Remembers the disclosure state of the row named `key` and reloads. A
/// selection hidden by it moves to that row.
void LayersPanel::SetKeyExpanded(const std::string& key, bool expanded) {
  if (expanded) {
    collapsed_.erase(key);
  } else {
    collapsed_.insert(key);
    for (const Entry& e : entries_) {
      if (e.key != key) continue;
      const bool in_source = selected_.source == SourceKey(e.source);
      const bool in_layer = in_source && selected_.index == e.index;
      if (e.layer < 0 ? in_source
                      : e.sub < 0 ? in_layer : in_layer && selected_.sub.rfind(key + "|", 0) == 0)
        selected_ = {SourceKey(e.source), e.index, -1, e.sub < 0 ? std::string() : key};
      break;
    }
  }
  Reload();
}

bool LayersPanel::Move(int from, int to) {
  const std::string error = host_.MoveLayer(from, to);
  if (!error.empty()) error_bell();
  Reload();
  return error.empty();
}

/// Moves Sources row `from_entry` to where row `to_entry` is: a source to
/// another source's place, a layer to another layer's place in the same source,
/// or a rule to another rule's place in the same layer.
bool LayersPanel::MoveSourceRow(int from_entry, int to_entry) {
  const int n = static_cast<int>(entries_.size());
  if (from_entry < 0 || from_entry >= n || to_entry < 0 || to_entry >= n || from_entry == to_entry)
    return false;
  const Entry from = entries_[from_entry];
  const Entry to = entries_[to_entry];
  std::string error;
  if (from.layer < 0) {
    if (to.source == from.source) return false;
    selected_ = {SourceKey(from.source)};
    error = host_.MoveSource(from.source, to.source);
  } else if (from.rule >= 0) {
    if (to.layer != from.layer || to.rule < 0) {
      error_bell();
      return false;
    }
    selected_ = {SourceKey(from.source), from.index, to.rule};
    error = host_.MoveRule(from.layer, from.rule, to.rule);
  } else {
    if (to.layer == from.layer) return false;
    if (to.layer < 0 || to.source != from.source) {
      error_bell();
      return false;
    }
    selected_ = {SourceKey(from.source), to.index};
    error = host_.MoveLayer(from.layer, to.layer);
  }
  if (!error.empty()) error_bell();
  Reload();
  return error.empty();
}

bool LayersPanel::MoveSelectedSourceRow(int delta) {
  const Gtk::ListBoxRow* row = sources_.get_selected_row();
  if (!row) return false;
  const int index = row->get_index();
  if (index < 0 || index >= static_cast<int>(entries_.size())) return false;
  const Entry e = entries_[index];
  if (e.sub >= 0) return false;
  if (e.rule >= 0) {
    const int to = e.rule + delta;
    if (to < 0 || to >= host_.RuleCount(e.layer)) return false;
    selected_ = {SourceKey(e.source), e.index, to};
    const std::string error = host_.MoveRule(e.layer, e.rule, to);
    if (!error.empty()) error_bell();
    Reload();
    return error.empty();
  }
  if (e.layer < 0) {
    const int to = e.source + delta;
    if (to < 0 || to >= host_.SourceCount()) return false;
    selected_ = {SourceKey(e.source)};
    const std::string error = host_.MoveSource(e.source, to);
    if (!error.empty()) error_bell();
    Reload();
    return error.empty();
  }
  const int to = e.index + delta;
  if (to < 0 || to >= host_.SourceLayerCount(e.source)) return false;
  selected_ = {SourceKey(e.source), to};
  const std::string error = host_.MoveLayer(e.layer, host_.SourceLayerRow(e.source, to));
  if (!error.empty()) error_bell();
  Reload();
  return error.empty();
}

void LayersPanel::ShowMenuAt(int index, double x, double y) {
  if (index < 0 || index >= static_cast<int>(entries_.size())) return;
  if (Gtk::ListBoxRow* row = sources_.get_row_at_index(index)) sources_.select_row(*row);
  const Entry e = entries_[index];
  // The menu's commands act on the current layer, so the row is made current first.
  if (e.layer < 0) host_.SelectSource(e.source);
  else if (e.rule >= 0) host_.SelectRule(e.layer, e.rule);
  else host_.SelectLayer(e.layer);

  const bool source = e.layer < 0, rule = e.rule >= 0;
  const int count = rule     ? host_.RuleMenuEntryCount()
                    : source ? host_.SourceMenuEntryCount()
                             : host_.LayerMenuEntryCount();
  auto model = Gio::Menu::create();
  auto section = Gio::Menu::create();
  menu_actions_ = Gio::SimpleActionGroup::create();
  for (int i = 0; i < count; ++i) {
    const fv::desk::HostMenuEntry m = rule     ? host_.RuleMenuEntryAt(i)
                                      : source ? host_.SourceMenuEntryAt(i)
                                               : host_.LayerMenuEntryAt(i);
    if (m.kind == fv::desk::kMenuSeparator) {
      if (section->get_n_items() > 0) model->append_section(section);
      section = Gio::Menu::create();
      continue;
    }
    if (m.kind != fv::desk::kMenuCommand) continue;
    const std::string name = ActionNameFor(m.id);
    const std::string id = m.id;
    auto action = menu_actions_->add_action(name, [this, id] { execute_(id); });
    action->set_enabled(host_.IsEnabled(id));
    section->append(m.label, "ctx." + name);
  }
  if (section->get_n_items() > 0) model->append_section(section);
  insert_action_group("ctx", menu_actions_);
  menu_.set_menu_model(model);

  double bx = x, by = y;
  sources_.translate_coordinates(*this, x, y, bx, by);
  menu_.set_pointing_to(Gdk::Rectangle(static_cast<int>(bx), static_cast<int>(by), 1, 1));
  menu_.popup();
}

void LayersPanel::UpdateButtons() {
  if (views_.get_visible_child_name() == "sources") {
    const Gtk::ListBoxRow* selected = sources_.get_selected_row();
    const int index = selected ? selected->get_index() : -1;
    bool up = false, down = false;
    if (index >= 0 && index < static_cast<int>(entries_.size())) {
      const Entry& e = entries_[index];
      const int place = e.layer < 0 ? e.source : e.rule >= 0 ? e.rule : e.index;
      const int count = e.layer < 0    ? host_.SourceCount()
                        : e.rule >= 0 ? host_.RuleCount(e.layer)
                                      : host_.SourceLayerCount(e.source);
      up = e.sub < 0 && place > 0;
      down = e.sub < 0 && place + 1 < count;
    }
    up_.set_sensitive(up);
    down_.set_sensitive(down);
    return;
  }
  const Gtk::ListBoxRow* selected = list_.get_selected_row();
  const int row = selected ? selected->get_index() : -1;
  up_.set_sensitive(row > 0);
  down_.set_sensitive(row >= 0 && row + 1 < host_.LayerCount());
}

void LayersPanel::OnSelected() {
  UpdateButtons();
  const Gtk::ListBoxRow* selected = list_.get_selected_row();
  if (reloading_ || !selected) return;
  const int row = selected->get_index();
  selected_ = Selection();  // the Sources view follows the current layer
  if (host_.LayerCurrent(row)) return;
  host_.SelectLayer(row);
  // Rebuilt after the click has finished with the row it landed on.
  Glib::signal_idle().connect_once(sigc::mem_fun(*this, &LayersPanel::Reload));
}

void LayersPanel::OnSourceSelected() {
  UpdateButtons();
  const Gtk::ListBoxRow* selected = sources_.get_selected_row();
  if (reloading_ || !selected) return;
  const int index = selected->get_index();
  if (index < 0 || index >= static_cast<int>(entries_.size())) return;
  const Entry e = entries_[index];
  selected_ = {SourceKey(e.source), e.index, e.rule, e.sub >= 0 ? e.key : std::string()};
  if (e.layer < 0) {
    if (host_.SourceCurrent(e.source)) return;
    host_.SelectSource(e.source);
  } else {
    if (host_.LayerCurrent(e.layer) && host_.CurrentRule() == e.rule) return;
    if (e.rule >= 0) host_.SelectRule(e.layer, e.rule);
    else host_.SelectLayer(e.layer);
  }
  Glib::signal_idle().connect_once(sigc::mem_fun(*this, &LayersPanel::Reload));
}

}  // namespace peregrine
