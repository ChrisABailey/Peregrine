// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "map_window.h"

#include "app_paths.h"
#include "package_icon.h"

#include <filesystem>
#include <iostream>
#include <map>

namespace peregrine {
namespace {

/// The menu bar and status bar paint the window background, and the status
/// bar a top rule, so a snapshot of the content shows them as the window does.
constexpr char kCss[] =
    ".menu-bar-row { background-color: @window_bg_color; }"
    ".status-bar { background-color: @window_bg_color; border-top: 1px solid @borders;"
    " padding: 4px 10px; }"
    ".job-bar trough, .job-bar progress { min-width: 0; }"
    ".job-cancel { min-height: 0; margin: -2px 0; padding: 0 8px; }"
    ".layer-tree row { padding: 3px 8px; min-height: 22px; }"
    ".expander { min-width: 16px; min-height: 16px; padding: 0; }";

void InstallCss() {
  static bool installed = false;
  if (installed) return;
  installed = true;
  auto provider = Gtk::CssProvider::create();
  provider->load_from_data(kCss);
  Gtk::StyleContext::add_provider_for_display(Gdk::Display::get_default(), provider,
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

void SetUpLabel(Gtk::Label& label) {
  label.set_xalign(0);
  label.set_ellipsize(Pango::EllipsizeMode::END);
  label.set_single_line_mode(true);
}

/// The version the log's first line names; the app has no release number yet.
constexpr char kAppVersion[] = "(unversioned)";

/// The shell's own state, which DeskKit's settings do not hold; the macOS app
/// keeps the same key in its user defaults.
constexpr char kShellGroup[] = "Peregrine";
constexpr char kLayersShownKey[] = "LayersPanelShown";

std::string ShellStatePath() {
  return Glib::build_filename(Glib::get_user_config_dir(), "peregrine", "shell.ini");
}

/// The remembered layers panel state; false when none was saved.
bool ReadLayersShown() {
  try {
    auto file = Glib::KeyFile::create();
    file->load_from_file(ShellStatePath());
    return file->get_boolean(kShellGroup, kLayersShownKey);
  } catch (const Glib::Error&) {
    return false;
  }
}

/// Saves `shown` into the shell state file, keeping its other keys. Failures
/// are reported on stderr: the panel state is a convenience.
void WriteLayersShown(bool shown) {
  const std::string path = ShellStatePath();
  auto file = Glib::KeyFile::create();
  try {
    file->load_from_file(path, Glib::KeyFile::Flags::KEEP_COMMENTS);
  } catch (const Glib::Error&) {
  }
  try {
    if (file->has_key(kShellGroup, kLayersShownKey) && file->get_boolean(kShellGroup, kLayersShownKey) == shown)
      return;
  } catch (const Glib::Error&) {
  }
  file->set_boolean(kShellGroup, kLayersShownKey, shown);
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
  try {
    file->save_to_file(path);
  } catch (const Glib::Error& e) {
    std::cerr << "Peregrine: could not save " << path << ": " << e.what() << "\n";
  }
}

}  // namespace

MapWindow::MapWindow()
    : host_(fv::desk::DeskHost::Create()),
      canvas_(*host_),
      menus_(*host_, [this](const std::string& id) { Execute(id); }) {
  host_->SetPropertiesTabs(true);
  host_->SetAppDataDir(AppDataDirectory());
  const std::string settings_error = host_->LoadSettings(std::string());
  const std::string log_error = host_->StartLog(std::string(), kAppVersion);
  if (!log_error.empty()) std::cerr << "Peregrine: no log file: " << log_error << "\n";
  // The shipped tilemaker profile and config, which OpenStreetMap tile builds need.
  host_->EnablePackBuilder(std::string());
  // Overlay packages: those shipped with the app, then the user's. The version
  // is left out, which skips each package's minimum-version check.
  host_->LoadPackages(SystemPackagesDirectory(), std::string(), std::string());
  // The user's tools.json: tools added to or hidden from the Tools menu.
  const std::string tools_error = host_->LoadToolConfig(std::string());
  if (!tools_error.empty()) std::cerr << "Peregrine: " << tools_error << "\n";
  InstallCss();
  set_title("Peregrine");
  set_default_size(1100, 750);
  set_size_request(400, 300);
  set_titlebar(header_);
  header_.pack_start(toolbar_);
  insert_action_group(CommandMenus::kActionPrefix, menus_.actions());
  // DeskKit's menus, then Help, which the macOS app also adds in its shell.
  add_action("show-log", sigc::mem_fun(*this, &MapWindow::ShowLog));
  auto help = Gio::Menu::create();
  help->append("Show Log", "win.show-log");
  auto bar = Gio::Menu::create();
  bar->append_section(menus_.menu_bar());
  bar->append_submenu("Help", help);
  menu_bar_.set_menu_model(bar);
  menu_bar_.add_css_class("menu-bar-row");

  // Three equal thirds keep the scale centred whatever the sides hold.
  for (Gtk::Label* l : {&feedback_label_, &scale_label_, &product_label_, &position_label_,
                        &elevation_label_})
    SetUpLabel(*l);
  for (Gtk::Label* l : {&position_label_, &elevation_label_}) l->add_css_class("numeric");
  status_left_.append(feedback_label_);
  SetUpJobRow();
  status_left_.append(job_row_);
  status_centre_.set_halign(Gtk::Align::CENTER);
  status_centre_.append(scale_label_);
  status_centre_.append(product_label_);
  status_right_.set_halign(Gtk::Align::END);
  status_right_.append(position_label_);
  status_right_.append(elevation_label_);
  status_bar_.set_homogeneous(true);
  status_bar_.add_css_class("status-bar");
  status_bar_.append(status_left_);
  status_bar_.append(status_centre_);
  status_bar_.append(status_right_);
  // The map and the layers panel docked at its right; the map takes the slack.
  layers_ = std::make_unique<LayersPanel>(*host_, [this](const std::string& id) { Execute(id); });
  split_.set_start_child(canvas_);
  split_.set_end_child(*layers_);
  split_.set_resize_start_child(true);
  split_.set_shrink_start_child(false);
  split_.set_resize_end_child(false);
  split_.set_shrink_end_child(false);
  split_.set_vexpand(true);
  content_.append(menu_bar_);
  content_.append(split_);
  content_.append(status_bar_);
  set_child(content_);
  map_menu_.set_has_arrow(false);
  map_menu_.set_halign(Gtk::Align::START);
  map_menu_.set_parent(content_);
  canvas_.grab_focus();

  canvas_.signal_menu().connect([this](double x, double y) { return ShowMapMenu(x, y); });
  canvas_.signal_status_changed().connect([this] { RefreshStatus(); });
  canvas_.signal_error().connect([this](const std::string& e) { PresentError("Peregrine", e); });
  canvas_.signal_tick().connect([this](const fv::desk::HostTick& t) { Handle(t); });
  signal_close_request().connect(sigc::mem_fun(*this, &MapWindow::OnCloseRequest), false);
  host_->SetRequestHandler(
      [](void* context) { static_cast<MapWindow*>(context)->AnswerRequest(); }, this);
  SetLayersShown(ReadLayersShown());
  RefreshStatus();
  UpdateMenus();
  if (!settings_error.empty()) {
    Glib::signal_idle().connect_once(
        [this, settings_error] { PresentError("Settings could not be read", settings_error); });
  }
}

MapWindow::~MapWindow() {
  // Unmapped here, while the host lives: the base destructor's unmap sends the
  // canvas a pointer leave, which would reach a destroyed host.
  set_visible(false);
  host_->SetRequestHandler(nullptr, nullptr);
  map_menu_.unparent();
}

/// Copies the host's status bar text and hover tool tip into the window.
void MapWindow::RefreshStatus() {
  feedback_label_.set_text(host_->StatusFeedback());
  feedback_label_.set_visible(!host_->StatusFeedback().empty());
  scale_label_.set_text(host_->StatusScale());
  product_label_.set_text(host_->StatusProduct());
  position_label_.set_text(host_->StatusPosition());
  elevation_label_.set_text(host_->StatusElevation());
  const std::string tip = host_->HoverToolTip();
  if (tip != tooltip_) {
    tooltip_ = tip;
    canvas_.set_tooltip_text(tip);
    canvas_.set_has_tooltip(!tip.empty());
  }
}

// MARK: Catalog and commands

bool MapWindow::OpenCatalog(const std::string& path) {
  const std::string error = host_->OpenCatalog(path);
  if (!error.empty()) {
    PresentError("Could not open the map catalog", error);
    return false;
  }
  CatalogDidChange();
  RefreshStatus();
  return true;
}

void MapWindow::OpenStartupCatalog() {
  const std::string error = host_->OpenStartupCatalog(std::string());
  CatalogDidChange();
  RefreshStatus();
  if (!error.empty()) PresentError("Could not open the map catalog", error);
}

void MapWindow::SaveView() {
  host_->RememberView();
  const std::string error = host_->SaveUserSettings();
  if (!error.empty()) std::cerr << "Peregrine: settings not saved: " << error << "\n";
}

/// Remembers the catalog's name for the title.
void MapWindow::CatalogDidChange() {
  const std::string path = host_->CatalogPath();
  if (path.empty() || path == ":memory:") return;
  catalog_title_ = "Peregrine — " + std::filesystem::path(path).stem().string();
  UpdateTitle();
}

/// Titles the window after the current or topmost overlay file, or the
/// catalog when no overlay file is open.
void MapWindow::UpdateTitle() {
  const std::string document = host_->DocumentName();
  const std::string title = document.empty() ? catalog_title_ : document;
  if (get_title().raw() != title) set_title(title);
}

/// Reacts to what the host reports each frame: menus, the catalog, notices,
/// and anything that can change a command's enabled or checked state.
void MapWindow::Handle(const fv::desk::HostTick& t) {
  UpdateTitle();
  if (t.menus_changed) UpdateMenus();
  if (t.catalog_changed) CatalogDidChange();
  if (t.job_changed) UpdateJob();
  if (t.options_requested) {
    const int kind = host_->TakeOptionsRequest();
    if (kind >= 0 && kind < static_cast<int>(options_.size())) {
      ShowPanel(options_[static_cast<size_t>(kind)],
                [this, kind] { return std::make_unique<OptionsWindow>(*host_, kind, *this); });
    }
  }
  if (t.sources_requested && host_->TakeSourcesRequest()) ShowDataSources();
  if (t.profile_requested && host_->TakeRouteProfileRequest())
    ShowPanel(profile_, [this] { return std::make_unique<ProfileWindow>(*host_, *this); });
  if (t.profile_changed && profile_ && profile_->get_visible()) profile_->Reload();
  if (t.ownship_requested && host_->TakeOwnshipRequest())
    ShowPanel(ownship_, [this] { return std::make_unique<OwnshipWindow>(*host_, *this); });
  if (t.ownship_changed && ownship_ && ownship_->get_visible()) ownship_->Reload();
  if (t.info_requested && host_->TakeItemInfoRequest())
    ShowPanel(item_info_, [this] { return std::make_unique<ItemInfoWindow>(*host_, *this); });
  if (t.layers_requested && host_->TakeLayersRequest()) SetLayersShown(true);
  if (t.layers_hide_requested && host_->TakeLayersHideRequest()) SetLayersShown(false);
  if (t.layers_changed && layers_->get_visible()) layers_->Reload();
  if (t.find_requested && host_->TakeFindRequest()) ShowFind();
  if (t.web_requested && host_->TakeAddWebLayerRequest()) {
    ShowPanel(add_web_layer_, [this] { return std::make_unique<AddWebLayerWindow>(*host_, *this); });
    add_web_layer_->FocusField();
  }
  if (t.web_changed && add_web_layer_) add_web_layer_->Reload();
  if (t.form_requested && host_->TakeFeatureFormRequest())
    ShowPanel(feature_form_, [this] { return std::make_unique<FeatureFormWindow>(*host_, *this); });
  if (t.table_requested && host_->TakeAttributeTableRequest())
    ShowPanel(attribute_table_, [this] { return std::make_unique<AttributeTableWindow>(*host_, *this); });
  if (t.style_requested && host_->TakeLayerStyleRequest())
    ShowPanel(layer_style_, [this] { return std::make_unique<LayerStyleWindow>(*host_, *this); });
  if (t.new_layer_requested && host_->TakeNewLayerRequest())
    ShowPanel(new_layer_, [this] { return std::make_unique<NewLayerWindow>(*host_, *this); });
  if (t.properties_requested && host_->TakeLayerPropertiesRequest())
    ShowPanel(properties_, [this] { return std::make_unique<PropertiesWindow>(*host_, *this); });
  if (t.overlay_manager_requested && host_->TakeOverlayManagerRequest())
    PresentNotice("The Overlay Manager window is not available on Linux yet.");
  if (t.pack_builder_requested && host_->TakePackBuilderRequest())
    PresentNotice("The Build Pippin Pack window is not available on Linux yet.");
  AnswerRuleRequests(t);
  if (t.features_changed) FeaturesDidChange();
  if (t.new_frame || t.redraw || t.status_changed || t.catalog_changed || t.job_changed)
    menus_.Refresh();
  const std::string notice = host_->TakeNotice();
  if (!notice.empty()) PresentNotice(notice);
}

/// Takes the rule menu's requests for windows this shell does not have, and says so.
void MapWindow::AnswerRuleRequests(const fv::desk::HostTick& t) {
  const char* what = nullptr;
  if (t.add_rule_requested && host_->TakeAddRuleRequest()) what = "Adding a rule";
  if (t.rule_rename_requested && host_->TakeRuleRenameRequest()) what = "Renaming a rule";
  if (t.rule_type_requested && host_->TakeRuleTypeRequest()) what = "Changing a rule's type";
  if (t.rule_filter_requested && host_->TakeRuleFilterRequest()) {
    host_->CloseRuleFilter();
    what = "Editing a rule's filter";
  }
  if (t.rule_style_requested && host_->TakeRuleStyleRequest()) {
    host_->CloseRuleStyle();
    what = "Editing a rule's style";
  }
  if (what) PresentNotice(std::string(what) + " is not available on Linux yet.");
}

bool MapWindow::ShowMapMenu(double x, double y) {
  const int count = host_->OpenMapMenu(x, y);
  if (count <= 0) return false;
  std::vector<ContextMenuEntry> entries;
  for (int i = 0; i < count; ++i)
    entries.push_back({host_->MapMenuEntryAt(i), host_->MapMenuEntryEnabled(i), host_->MapMenuEntryChecked(i)});
  const ContextMenu menu = BuildContextMenu(entries, [this](int i) { host_->RunMapMenuEntry(i); });
  map_menu_.insert_action_group(ContextMenu::kActionPrefix, menu.actions);
  map_menu_.set_menu_model(menu.model);
  double cx = x, cy = y;
  canvas_.translate_coordinates(content_, x, y, cx, cy);
  map_menu_.set_pointing_to(Gdk::Rectangle(static_cast<int>(cx), static_cast<int>(cy), 1, 1));
  map_menu_.popup();
  return true;
}

void MapWindow::SetLayersShown(bool shown) {
  if (shown) layers_->Reload();
  layers_->set_visible(shown);
  host_->SetLayersShown(shown);
  menus_.Refresh();
  WriteLayersShown(shown);
}

template <typename W, typename Make>
void MapWindow::ShowPanel(std::unique_ptr<W>& window, Make make) {
  if (window) window->Reload();
  else window = make();
  window->present();
}

/// Hides a form, table or style dialog whose model closed, follows the tabs of
/// Properties, and refreshes the table. The form is not rebuilt here: it holds
/// the user's edits.
void MapWindow::FeaturesDidChange() {
  if (feature_form_ && !host_->FeatureFormOpen()) feature_form_->set_visible(false);
  // The style dialog shows one feature's style; a layer's style is a tab of Properties.
  if (layer_style_ && !(host_->LayerStyleOpen() && host_->LayerStyleIsFeature())) layer_style_->set_visible(false);
  if (properties_ && properties_->get_visible() && !properties_->Refresh()) properties_->set_visible(false);
  if (attribute_table_) {
    if (!host_->AttributeTableOpen()) attribute_table_->set_visible(false);
    else if (attribute_table_->get_visible()) attribute_table_->Reload();
  }
}

/// Answers the host's question with a modal dialog. The map holds still
/// meanwhile: the host is inside the call that asked.
void MapWindow::AnswerRequest() {
  canvas_.SetHeld(true);
  peregrine::AnswerRequest(*host_, *this);
  canvas_.SetHeld(false);
}

void MapWindow::SetUpJobRow() {
  // The bar's own minimum width would leave no room for the text beside it.
  job_bar_.add_css_class("job-bar");
  job_bar_.set_size_request(80, -1);
  job_bar_.set_valign(Gtk::Align::CENTER);
  SetUpLabel(job_label_);
  job_label_.add_css_class("caption");
  // A button of the usual height would make the status bar taller.
  job_cancel_.add_css_class("job-cancel");
  job_cancel_.add_css_class("caption");
  job_cancel_.set_valign(Gtk::Align::CENTER);
  job_cancel_.set_focus_on_click(false);
  job_cancel_.signal_clicked().connect([this] { host_->CancelJob(); });
  job_row_.append(job_bar_);
  job_row_.append(job_label_);
  job_row_.append(job_cancel_);
  job_row_.set_visible(false);
}

/// Shows, advances or dismisses the progress of a background job: a dialog for
/// a catalog build or import, the status bar for an OpenStreetMap tile build,
/// which can take many minutes and leaves the map usable.
void MapWindow::UpdateJob() {
  if (data_sources_) data_sources_->Reload();
  const bool tiles = host_->JobActive() && host_->JobIsOsmTiles();
  job_row_.set_visible(tiles);
  if (tiles) {
    job_bar_.set_fraction(host_->JobFraction());
    job_label_.set_text(host_->JobText());
    job_label_.set_tooltip_text(host_->JobText());
  }
  if (tiles || !host_->JobActive()) {
    job_dialog_.reset();
    return;
  }
  if (!job_dialog_) {
    job_dialog_ = std::make_unique<JobDialog>(*this, "Building the map catalog",
                                              [this] { host_->CancelJob(); });
    job_dialog_->present();
  }
  job_dialog_->Update(host_->JobFraction(), host_->JobText());
}

void MapWindow::ShowDataSources() {
  if (data_sources_) {
    data_sources_->Reload();
    data_sources_->present();
    return;
  }
  data_sources_ = std::make_unique<DataSourcesWindow>(
      *host_, *this,
      [this](const std::string& message, const std::string& detail, Gtk::Window& parent) {
        PresentError(message, detail, parent);
      });
  data_sources_->present();
}

void MapWindow::ShowFind() {
  if (!find_) find_ = std::make_unique<FindWindow>(*host_, *this);
  find_->present();
  find_->FocusField();
}

void MapWindow::ShowLog() {
  const std::string path = host_->LogFilePath();
  if (path.empty()) {
    PresentError("No log file", "The application log could not be started.");
    return;
  }
  auto launcher = Gtk::FileLauncher::create(Gio::File::create_for_path(path));
  launcher->launch(*this, [this, launcher](const Glib::RefPtr<Gio::AsyncResult>& result) {
    try {
      launcher->launch_finish(result);
    } catch (const Glib::Error& e) {
      PresentError("Could not open the log", e.what());
    }
  });
}

void MapWindow::GoTo(double lat, double lon, double scale) {
  host_->GoTo(lat, lon, scale > 0 ? scale : host_->ScaleDenom());
}

void MapWindow::Execute(const std::string& command_id) {
  const std::string error = host_->Execute(command_id);
  if (!error.empty()) PresentError("Command failed", error);
  if (host_->QuitRequested()) {
    close();
    return;
  }
  menus_.Refresh();
}

void MapWindow::UpdateMenus() {
  if (menus_.Rebuild()) RebuildToolbar();
  menus_.Refresh();
  // The window is added to the application after construction; the
  // shortcuts are installed on the first update after that.
  Glib::RefPtr<Gtk::Application> app = get_application();
  if (!app) return;
  for (const std::string& action : accelerated_actions_) app->unset_accels_for_action(action);
  accelerated_actions_.clear();
  for (const auto& [action, accel] : menus_.accelerators()) {
    app->set_accels_for_action(action, {accel});
    accelerated_actions_.push_back(action);
  }
}

/// Replaces the header bar's buttons when the toolbar's commands changed: one
/// icon button per command, a toggle for a checkable one, and a gap between
/// groups.
void MapWindow::RebuildToolbar() {
  if (menus_.toolbar() == toolbar_items_ && toolbar_.get_first_child() != nullptr) return;
  toolbar_items_ = menus_.toolbar();
  while (Gtk::Widget* child = toolbar_.get_first_child()) toolbar_.remove(*child);
  for (const ToolbarItem& item : toolbar_items_) {
    if (item.command.empty()) {
      auto* gap = Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::VERTICAL);
      gap->add_css_class("spacer");
      toolbar_.append(*gap);
      continue;
    }
    Gtk::Button* button = item.checkable ? Gtk::make_managed<Gtk::ToggleButton>()
                                         : Gtk::make_managed<Gtk::Button>();
    if (Gtk::Widget* icon = MakeIcon(item.icon)) {
      button->set_child(*icon);
      button->add_css_class("image-button");
    } else {
      button->set_label(item.label);
    }
    button->set_tooltip_text(item.label);
    button->set_action_name(item.action);
    button->set_focus_on_click(false);
    toolbar_.append(*button);
  }
}

/// Closing the window runs DeskKit's quit, which asks about each unsaved
/// overlay; a cancel keeps the window open.
bool MapWindow::OnCloseRequest() {
  if (!host_->QuitRequested()) host_->Execute("app.quit");
  return !host_->QuitRequested();
}

void MapWindow::PresentError(const std::string& message, const std::string& detail) {
  PresentError(message, detail, *this);
}

void MapWindow::PresentError(const std::string& message, const std::string& detail,
                             Gtk::Window& parent) {
  std::cerr << message << ": " << detail << "\n";
  auto alert = Gtk::AlertDialog::create(message);
  alert->set_detail(detail);
  alert->show(parent);
}

void MapWindow::PresentNotice(const std::string& notice) {
  Gtk::AlertDialog::create(notice)->show(*this);
}

// MARK: Snapshot

void MapWindow::PrepareSnapshot() {
  canvas_.RenderNow();
  RefreshStatus();
}

std::string MapWindow::WriteSnapshot(const std::string& path) {
  PrepareSnapshot();
  const int w = content_.get_width();
  const int h = content_.get_height();
  GtkNative* native = gtk_widget_get_native(GTK_WIDGET(gobj()));
  GskRenderer* renderer = native ? gtk_native_get_renderer(native) : nullptr;
  if (w <= 0 || h <= 0 || !renderer) return "the window is not shown";
  const double scale = canvas_.get_scale_factor();

  // The content is drawn through the window, as in a frame, then moved to
  // the origin; a widget paintable would hold only the last painted frame.
  graphene_rect_t bounds;
  if (!gtk_widget_compute_bounds(GTK_WIDGET(content_.gobj()), GTK_WIDGET(gobj()), &bounds))
    return "the window is not laid out";
  GtkSnapshot* snapshot = gtk_snapshot_new();
  gtk_snapshot_scale(snapshot, static_cast<float>(scale), static_cast<float>(scale));
  const graphene_point_t origin = GRAPHENE_POINT_INIT(-bounds.origin.x, -bounds.origin.y);
  gtk_snapshot_translate(snapshot, &origin);
  gtk_widget_snapshot_child(GTK_WIDGET(gobj()), GTK_WIDGET(content_.gobj()), snapshot);
  GskRenderNode* node = gtk_snapshot_free_to_node(snapshot);
  if (!node) return "nothing was drawn";
  const graphene_rect_t viewport = GRAPHENE_RECT_INIT(
      0.f, 0.f, static_cast<float>(w * scale), static_cast<float>(h * scale));
  GdkTexture* texture = gsk_renderer_render_texture(renderer, node, &viewport);
  gsk_render_node_unref(node);
  const bool saved = texture && gdk_texture_save_to_png(texture, path.c_str());
  if (texture) g_object_unref(texture);
  if (!saved) return "could not write " + path;

  std::cerr << std::filesystem::path(path).filename().string() << ": " << host_->StatusScale()
            << " | " << host_->StatusProduct() << " | " << host_->StatusMessage() << "\n";
  return std::string();
}

}  // namespace peregrine
