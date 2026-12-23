// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_desk_desk.h — the desktop application model of one map window.
///
/// `Desk` composes the fv::app layer (type registry, overlay stack, session,
/// editors), the catalog and its map groups, the ViewKit map view, the
/// command registry and the menu model. Every user action is a command; the
/// dynamic ones (one per map group with data, per projection, per overlay
/// type, per open file overlay, per editor tool) are re-registered whenever
/// what they list changes, and the menus are rebuilt after. A native shell
/// implements `DeskShell` and renders `menus()`; it holds no state of its own.
/// Single-threaded: call from the UI thread.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "fv_desk_attribute_table.h"
#include "fv_desk_catalog_build.h"
#include "fv_desk_osm_tiles.h"
#include "fv_desk_commands.h"
#include "fv_desk_feature_form.h"
#include "fv_desk_layer_fields.h"
#include "fv_desk_layer_properties.h"
#include "fv_desk_layer_style.h"
#include "fv_desk_layers.h"
#include "fv_desk_sources.h"
#include "fv_desk_map_groups.h"
#include "fv_desk_menu_model.h"
#include "fv_desk_feeds.h"
#include "fv_desk_moving_map.h"
#include "fv_desk_ownship.h"
#include "fv_desk_options.h"
#include "fv_desk_packages.h"
#include "fv_desk_profile.h"
#include "fv_desk_query.h"
#include "fv_desk_route_key.h"
#include "fv_desk_rule_style.h"
#include "fv_desk_search.h"
#include "fv_desk_tools.h"
#include "fv_desk_vector_map.h"
#include "fv_desk_web_layers.h"
#include "fv_desk_workspace.h"
#include "fv_desk_pack_session.h"
#include "fv_pack_build.h"
#include "fv_view_lens.h"
#include "fv_view_map_view.h"
#include "fvkit/app/capabilities.h"
#include "fvkit/app/editor.h"
#include "fvkit/app/pick.h"
#include "fvkit/app/session.h"
#include "fvkit/app/shell.h"
#include "fvkit/app/type_registry.h"
#include "fvkit/app/undo.h"
#include "fvkit/overlay/manager.h"

namespace fv {
class Catalog;
class Settings;
struct IElevationSource;
struct KeyEvent;
class RoutePlanner;

namespace desk {

class EncImportJob;
class PackBuilderModel;

/// The native shell: every `AppShell` question plus the desktop extras.
class DeskShell : public app::AppShell {
 public:
  /// The menu model was rebuilt; regenerate the menu bar from `Desk::menus()`.
  virtual void MenusChanged() = 0;
  /// Quit completed (every document closed or discarded); end the app.
  virtual void Quit() = 0;
  /// Show the Overlay ▸ Options dialog over `model`; on OK the shell calls
  /// `Desk::ApplyOverlayOptions(*model)`.
  virtual void ShowOverlayOptions(std::shared_ptr<OptionsModel> model) = 0;
  /// Show a moving map's Feed dialog: one page, applied with
  /// `Desk::ApplyOverlayOptions(*model)`, that writes no settings.
  virtual void ShowFeedOptions(std::shared_ptr<OptionsModel> /*model*/) {}
  /// Show the Map ▸ Options dialog over `model`; on OK the shell calls
  /// `Desk::ApplyMapOptions(*model)`.
  virtual void ShowMapOptions(std::shared_ptr<OptionsModel> /*model*/) {}
  /// Show the Map Data Sources dialog; it works through `Desk::ScanRoots`,
  /// `AddScanRoot`, `RemoveScanRoot` and `GenerateCoverage`.
  virtual void ShowDataSources() {}
  /// Asks for a directory; "" when cancelled.
  virtual std::string ChooseDirectory(const std::string& /*title*/) { return std::string(); }
  /// An informational message for the user, such as a catalog build's result.
  virtual void ShowNotice(const std::string& /*text*/) {}
  /// Show (or bring forward) the route elevation profile window. It draws
  /// `Desk::route_profile()` and calls `Desk::CloseRouteProfile()` on close.
  virtual void ShowRouteProfile() {}
  /// Show (or bring forward) the Ownship window (View ▸ Ownship…). It draws
  /// `Desk::ownship_panel()` and drives the clock through `SeekReplay` and its siblings.
  virtual void ShowOwnship() {}
  /// Show (or bring forward) the layers panel. It reads `Desk::layers()` and
  /// changes the stack through `Desk::SetLayerVisible` and its siblings.
  virtual void ShowLayers() {}
  /// Hide the layers panel (the toolbar toggle). The shell reports the
  /// panel's state with `Desk::SetLayersShown`.
  virtual void HideLayers() {}
  /// Show or hide the Route Key window (the route editor's Route Key tool).
  /// It reads `Desk::route_key()`; the shell reports its state with
  /// `Desk::SetRouteKeyShown`.
  virtual void ShowRouteKey() {}
  virtual void HideRouteKey() {}
  /// Show (or bring forward) the Find dialog (Map ▸ Go To / Find…); it runs
  /// `Desk::Search` and moves with `Desk::GoToSearchRow`.
  virtual void ShowFind() {}
  /// Show (or bring forward) the feature form over `Desk::feature_form()`;
  /// the shell applies it through `Desk::ApplyFeatureForm`.
  virtual void ShowFeatureForm() {}
  /// Show (or bring forward) the attribute table over `Desk::attribute_table()`.
  virtual void ShowAttributeTable() {}
  /// Show (or bring forward) the style dialog over `Desk::layer_style()`; the
  /// shell applies it through `Desk::ApplyLayerStyle`.
  virtual void ShowLayerStyle() {}
  /// Show (or bring forward) the Layer Fields dialog over
  /// `Desk::layer_fields()`; the shell applies it through `Desk::ApplyLayerFields`.
  virtual void ShowLayerFields() {}
  /// Show (or bring forward) the New Layer dialog over `Desk::new_layer()`;
  /// the shell creates the layer through `Desk::CreateNewLayer`.
  virtual void ShowNewLayer() {}
  /// Show (or bring forward) the Add Web Layer dialog over
  /// `Desk::web_connection()`; the shell adds layers through `Desk::AddWebLayers`.
  virtual void ShowAddWebLayer() {}
  /// Show (or bring forward) the Properties sheet: `Desk::properties_title()`
  /// over `Desk::properties()`, read-only, and the further tabs
  /// `Desk::PropertiesTabs()` names, opened at `Desk::properties_tab()`.
  virtual void ShowLayerProperties() {}
  /// True when the shell's Properties dialog shows a layer's General,
  /// Symbology, Labels and Fields tabs. Layer Style… and Layer Fields… then
  /// open it on their tab instead of asking for their own dialogs.
  virtual bool HostsPropertiesTabs() const { return false; }
  /// Show (or bring forward) Select by Attributes over `Desk::select_query()`;
  /// the shell selects through `Desk::ApplySelectByAttributes`.
  virtual void ShowSelectByAttributes() {}
  /// Ask for a new rule's name and type, then call `Desk::AddRule` on the current layer.
  virtual void ShowAddRule() {}
  /// Start editing the current rule's name in place; commit through `Desk::RenameRule`.
  virtual void BeginRuleRename() {}
  /// Show (or bring forward) the Get Info window over `Desk::item_info()`, read-only.
  virtual void ShowItemInfo() {}
  /// Ask for the current rule's new type (`RuleTypes()`), then call `Desk::SetRuleType`.
  virtual void ShowRuleType() {}
  /// Show (or bring forward) the rule filter builder over `Desk::rule_filter()`;
  /// the shell applies it through `Desk::ApplyRuleFilter`.
  virtual void ShowRuleFilter() {}
  /// Show (or bring forward) the rule style pages over `Desk::rule_style()`;
  /// the shell applies them through `Desk::ApplyRuleStyle`.
  virtual void ShowRuleStyle() {}
  /// True when the shell has an Overlay Manager window; Tools ▸ Overlay
  /// Manager… is disabled otherwise.
  virtual bool ProvidesOverlayManager() const { return false; }
  /// Show (or bring forward) the Overlay Manager over `Desk::packages()`; it
  /// works through `Desk::InstallPackage`, `SetPackageEnabled` and `RemovePackage`.
  virtual void ShowOverlayManager() {}
  /// True when the shell has a Build Pippin Pack window; Tools ▸ Build Pippin
  /// Pack… is disabled otherwise.
  virtual bool ProvidesPackBuilder() const { return false; }
  /// Show (or bring forward) the pack builder over `model`; the AOI is edited
  /// on the map through `Desk::EditPackArea`.
  virtual void ShowPackBuilder(std::shared_ptr<PackBuilderModel> /*model*/) {}
  /// True when the shell can choose a pack for File ▸ Open Pippin Pack….
  virtual bool ProvidesPackSession() const { return false; }
  /// Ask for a pack (folder, pack.json or .pippinpack); the shell opens the
  /// choice with `Desk::OpenPack`.
  virtual void ChoosePackToOpen() {}
};

/// The status bar content (port/desktop-plan.md §1d), as text.
struct StatusBar {
  std::string scale;    ///< "1:50,000"
  std::string product;  ///< the series drawn, e.g. "cadrg GNC"; empty when none
  std::string message;  ///< e.g. the end of the raster ladder
  std::string feedback; ///< transient text from the map or an overlay, e.g. a hover hint
};

/// "1:50,000" — the denominator rounded to an integer, thousands separated.
std::string FormatScale(double scale_denom);

/// One Get Info choice on the map's context menu.
struct GetInfoSource {
  std::string name;   ///< ItemInfoSheet::source
  std::string layer;  ///< the layer's display name; tells equal names apart
  std::function<void()> show;
};

/// Appends the Get Info section to `root`, after a separator when `root` has
/// items. One source gives "<Name> Info…"; several give a "Get Info" submenu
/// with one "<Name>…" per source, in the order given. A name shared by several
/// sources gets " – <layer>" added when the layer is named otherwise. Nothing is appended for no sources.
void AppendGetInfo(app::MenuNode* root, const std::vector<GetInfoSource>& sources);

class Desk : public IOwnshipProvider {
 public:
  /// Registers fvkit's built-in overlay types and Desk's own commands. More
  /// overlay types may be registered on `types()` before `Refresh()`.
  /// `shell` and `settings` must outlive the Desk.
  Desk(DeskShell& shell, Settings& settings, MapGroups groups = MapGroups::Builtin());
  ~Desk();
  Desk(const Desk&) = delete;
  Desk& operator=(const Desk&) = delete;

  // MARK: Parts
  app::OverlayTypeRegistry& types() { return types_; }
  ToolRegistry& tools() { return tools_; }
  OverlayManager& overlays() { return overlays_; }
  app::OverlaySession& session() { return *session_; }
  DeskShell& shell() { return shell_; }
  app::EditorManager& editors() { return *editors_; }
  CommandRegistry& commands() { return commands_; }
  const MenuModel& menus() const { return menus_; }
  view::MapView& map_view() { return *view_; }
  /// The magnifier over the map view (port/magnifier-plan.md).
  view::Lens& lens() { return lens_; }
  const view::Lens& lens() const { return lens_; }
  /// What the map group can draw at `p`, finest first.
  std::vector<view::LadderProduct> ProductsAt(const GeoPoint& p) const;
  const MapGroups& groups() const { return groups_; }

  /// Re-registers the dynamic commands and rebuilds the menus. Needed only
  /// after registering overlay types; everything else refreshes itself.
  void Refresh();
  /// Registers the overlay types declared in each directory's manifests
  /// (fv_desk_overlay_manifest.h) and refreshes. Problems go to `warnings()`.
  /// Returns the ids registered.
  std::vector<app::TypeId> LoadOverlayManifests(const std::vector<std::string>& dirs);

  // MARK: Packages (port/extensions-plan.md)
  /// Scans the package locations, applies changes left for this launch,
  /// loads every enabled package and refreshes. Problems go to `warnings()`.
  /// `host_version` is checked against a package's `requires.peregrine`.
  void LoadPackages(const PackageDirs& dirs, const std::string& host_version = std::string());
  /// Null until `LoadPackages`.
  const PackageManager* packages() const { return packages_.get(); }
  /// Applies the user's tools.json (`ToolConfig`): registers its added tools
  /// and hides the excluded ones from the Tools menu, then refreshes. Call
  /// after `LoadPackages`; a problem goes to `warnings()` and is returned.
  Status LoadToolConfig(const std::string& path);
  const ToolConfig& tool_config() const { return tool_config_; }
  /// `PackageManager::Install`, then refreshes the menus when it loaded.
  Status InstallPackage(const std::string& path, InstallResult* result);
  /// `PackageManager::Link`, then refreshes the menus.
  Status LinkPackage(const std::string& dir, InstallResult* result);
  /// `PackageManager::SetEnabled`, then refreshes the menus.
  Status SetPackageEnabled(const std::string& id, bool enabled);
  /// `PackageManager::Remove`.
  Status RemovePackage(const std::string& id);
  /// `commands().Execute(id)`.
  Status Execute(const std::string& id);

  // MARK: Catalog and map group
  /// Opens a catalog database. On failure the current catalog is kept.
  Status OpenCatalog(const std::string& path);
  /// Uses a catalog the caller opened. `path` is what a workspace records.
  void SetCatalog(std::shared_ptr<Catalog> catalog, const std::string& path = std::string());
  /// The catalog's contents changed (a scan, a removed source): re-derives the
  /// groups with data, falls back to the first available group if the
  /// current one lost its data, and rebuilds the menus.
  void CatalogChanged();
  const std::shared_ptr<Catalog>& catalog() const { return catalog_; }
  /// The first DTED data source in the catalog, or null. Shared by Contour
  /// Lines and the TA Mask; read it only where the overlay stack may be read.
  const std::shared_ptr<IElevationSource>& elevation_source() const { return elevation_; }
  const std::string& catalog_path() const { return catalog_path_; }
  /// The file name of the current overlay, or of the topmost file overlay
  /// when the current one is not a file; "unnamed.<ext>" for one never saved;
  /// empty when the stack holds no file overlay. For the window title.
  std::string DocumentName() const;
  /// Terrain height at `p` in feet from the catalog's DTED; false where there
  /// is none. UI thread only: it reads its own source, not `elevation_source()`.
  bool ElevationFeetAt(const GeoPoint& p, double* feet);

  /// Sets the status bar's feedback text; "" clears it. The next hover
  /// replaces it.
  void SetFeedback(std::string text) { feedback_ = std::move(text); }
  /// The hover hint from the base map under the pointer; overlay and editor
  /// hints take precedence over it.
  void SetMapHint(app::HintText hint);
  /// The zoom the base map's last frame was drawn at, shown after the product
  /// in the status bar; none for a map that is not a tile pyramid.
  void SetBaseTileZoom(std::optional<TileZoom> zoom) { base_tile_zoom_ = zoom; }
  /// The floating tip for the pointer: the overlay hit's, else the base map's.
  const std::string& HoverToolTip() const { return tool_tip_; }

  /// The directories Generate Coverage scans, absolute. A catalog that has
  /// never saved a list offers the directories of its data sources.
  std::vector<std::string> ScanRoots() const;
  /// Adds a directory (made absolute) to the list and saves it in the
  /// catalog. A directory already covered by the list is refused; one that
  /// contains listed directories replaces them.
  Status AddScanRoot(const std::string& path);
  /// Removes a directory from the list and saves it. Coverage is unchanged
  /// until the next Generate Coverage.
  Status RemoveScanRoot(const std::string& path);
  /// Removes every data source and its coverage, then scans each listed
  /// directory in the background. Refused while a listed directory is
  /// unreachable, so an unmounted volume does not lose its coverage.
  Status GenerateCoverage();
  /// The running or just-finished build, or null.
  const CatalogBuild* catalog_build() const { return build_.get(); }
  /// True while a catalog build, an ENC import or an OSM tile build runs.
  bool Building() const {
    return build_ != nullptr || enc_import_ != nullptr || osm_tiles_ != nullptr;
  }
  /// True when the running job has finished and waits for `PollCatalogBuild`.
  bool JobFinished() const;
  /// Cancels the catalog build, ENC import or OSM tile build in progress.
  void CancelCatalogBuild();
  /// Starts `GenerateCoverage` when the open catalog file has data sources but
  /// no coverage, as after `Catalog::Open` upgraded an older format. The camera
  /// stays where it is moved meanwhile. Ok without starting anything otherwise.
  Status RescanIfEmptied();
  /// Picks up a finished job. A finished build refreshes the catalog's
  /// groups, recentres if the catalog had no map data before, and shows the
  /// build's summary; unless it was cancelled it then starts an OSM tile
  /// build when OSM rows are missing or stale. A finished tile build
  /// refreshes the groups and shows its summary. A finished import that installed a set starts a rescan
  /// of the charts directory's `enc` folder, and its summary waits for that
  /// rescan. Call from the UI thread; true when a job finished.
  bool PollCatalogBuild();
  /// Builds the `.mbtiles` of every catalogued `.osm.pbf` whose tiles are
  /// missing or stale, in the background (`OsmTileBuild`), with the tilemaker
  /// from the pack builder's settings and the pack defaults' config and
  /// profile. Needs a catalog file (in a pack session, the user's catalog
  /// the session replaced); refused while a job runs. Ok without starting
  /// anything when every set is current.
  Status BuildOsmTiles();
  /// The running or just-finished OSM tile build, or null.
  const OsmTileBuild* osm_tile_build() const { return osm_tiles_.get(); }
  /// The tilemaker Lua profile and config OSM tile builds use, as set
  /// (`osm_tiles.profile`, `osm_tiles.config`); "" means the pack defaults' file.
  std::string OsmTileProfile() const;
  std::string OsmTileConfig() const;
  /// Sets both files in the settings and the user settings ("" erases). A
  /// change updates the names scans expect (`SetOsmTileProfileNames`) and is
  /// reported once by `TakeOsmTileFilesChange`. Map Options does the same.
  void SetOsmTileFiles(const std::string& profile, const std::string& config);
  /// True once after the profile or config changed: the shell then asks
  /// whether to regenerate the tile sets now.
  bool TakeOsmTileFilesChange();
  /// Rescans the catalog's OSM data sources, so sets built with another
  /// profile or config read stale, then builds every missing or stale set.
  /// A running tile build is cancelled first; refused while a catalog build
  /// or ENC import runs, in a pack session, or without a catalog file.
  Status RegenerateOsmTiles();
  /// True when the running tile build has landed a set since the last `PollOsmTileSets`.
  bool OsmTileSetLanded() const {
    return osm_tiles_ && osm_tiles_->Progress().landed != osm_tiles_landed_;
  }
  /// Refreshes the catalog's groups when the running tile build has landed a
  /// set since the last call. UI thread; true when it had.
  bool PollOsmTileSets();
  /// Turns a redraw an overlay requested through its host, from any thread,
  /// into a shell invalidate. Call from the UI thread; true when one was pending.
  bool FlushOverlayRedraw();

  /// Imports ENC sets (NOAA zips or ENC_ROOT folders) into the charts
  /// directory (`enc.charts_dir`, else `DefaultChartsDir()`) in the
  /// background, adding that directory to the scan roots first. Needs a
  /// catalog file; refused while a job runs, and when the charts directory
  /// lies inside a scan root other than itself.
  Status ImportEncCharts(const std::vector<std::string>& sources);
  /// The running or just-finished import, or null.
  const EncImportJob* enc_import() const { return enc_import_.get(); }
  /// The charts directory imports go to, absolute; empty when none is known.
  std::string EncChartsDir() const;

  /// Files a pack job may leave unnamed (pippin.ini template, rules, font,
  /// palette); the shell sets its bundle's copies before the builder opens.
  void SetPackDefaults(pack::PackDefaults defaults);
  /// The pack builder's model, made on first use and kept while the desk lives.
  /// It starts with a catalog-mode job and reads the user's catalog, also
  /// during a pack session; catalog changes resolve its sources again.
  std::shared_ptr<PackBuilderModel> PackBuilder();
  /// Reads the open overlays the builder offers (`PackBuilderModel::RefreshOverlayOffers`).
  void RefreshPackOffers();
  /// Enters (or leaves) editing the pack area on the map. Entering adds the
  /// area overlay to the stack; leaving removes it.
  Status EditPackArea(bool on);
  /// True while the pack area overlay is being edited.
  bool EditingPackArea() const;
  /// Opens a pack session over the pack at `path` (`ReadPack`), closing any
  /// open one first. The pack's tiles replace the catalog, its styles, road
  /// graph and rules override the settings, its feature layers open
  /// read-only in file order (hidden ones invisible), its points open as an
  /// overlay above them and the view goes to its home bounds. A layer that
  /// does not open is skipped and listed in `pack_problems`. On failure nothing changes.
  Status OpenPack(const std::string& path);
  /// Ends the pack session: closes its points overlay and layers and restores
  /// the current overlay, catalog, map group, settings and view it replaced.
  void ClosePack();
  /// The open pack, or null.
  const PackContents* open_pack() const;
  /// The open pack's layers that were left out of the session, one line each; empty without one.
  const std::vector<std::string>& pack_problems() const;
  /// Follows the app's light or dark appearance; a pack session draws with
  /// the pack's dark style while dark, when the pack has one.
  void SetDarkAppearance(bool dark);
  /// Blocks until a running build finishes, then polls it; for tests. An OSM
  /// tile build the poll starts is left running.
  void WaitForCatalogBuild();
  /// Blocks until a running OSM tile build finishes, then polls it; for tests.
  void WaitForOsmTiles();

  /// The groups with coverage in the catalog, in table order.
  const std::vector<const MapGroup*>& AvailableGroups() const { return available_; }
  /// kNotFound for an unknown id; kUnsupported for a group without data.
  Status SelectGroup(const std::string& id);
  /// Null when no group has data.
  const MapGroup* CurrentGroup() const;
  /// Moves the camera to `center` at 1:`scale_denom` and chooses the product
  /// there afresh, as a group change does (the series ladder settles on the
  /// series nearest that scale).
  void GoTo(const GeoPoint& center, double scale_denom);

  // MARK: Find

  /// The Find dialog's query (`DeskSearch`): a coordinate, else the overlays,
  /// the routing graph and the vector base map on screen. `map_view_only`
  /// confines the base map to the view.
  std::vector<DeskSearchRow> Search(const std::string& text, bool map_view_only);
  /// What the last `Search` could not reach, for the status line.
  const DeskSearchNotes& search_notes() const { return search_->notes(); }
  /// Centres `row`; one with extent is fitted to the view, never closer than
  /// 1:2,500.
  void GoToSearchRow(const DeskSearchRow& row);

  // MARK: Web layers

  /// The Add Web Layer dialog's connection to one service.
  WebLayerConnection& web_connection() { return web_; }
  /// The remembered service URLs, most recent first.
  std::vector<std::string> RecentWebUrls() const;
  /// Opens the connection's ticked layers as overlays and remembers its URL.
  /// The first failure is returned; the layers before it stay open.
  Status AddWebLayers();
  /// Throws away the current web layer's cached tiles, so they are fetched again.
  Status RefreshWebLayer();
  /// Replaces the current feature-source layer's style with the one its
  /// source gave it (the default style when it gave none); one undoable step.
  Status ResetToServiceStyle();

  // MARK: Editing input
  /// True while an overlay editor is active (Tools ▸ Route and the like).
  bool Editing() const;
  /// Offer a pointer event, in points from the top-left, to the overlay stack.
  /// True when an overlay took it; the shell pans only when none did. Only an
  /// active editor or a mouse capture receives anything.
  bool OverlayPointerDown(double x_pt, double y_pt);
  /// `shift` extends a selection (shift-click, shift-drag box).
  bool OverlayPointerDown(double x_pt, double y_pt, bool shift);
  /// `clicks` is 2 for the second press of a double-click; a double-click
  /// on a feature being edited opens it in the feature form.
  bool OverlayPointerDown(double x_pt, double y_pt, bool shift, int clicks);
  bool OverlayPointerDrag(double x_pt, double y_pt);
  bool OverlayPointerUp(double x_pt, double y_pt);
  /// The map's right-click menu at `x_pt, y_pt` (points from the top-left):
  /// a section per overlay under the point, top first, holding the overlay's
  /// own items and, for an item with an editor, its Edit item; then the Get
  /// Info section (AppendGetInfo). No children when nothing is there.
  app::MenuNode MapContextMenu(double x_pt, double y_pt);
  /// The overlay sections of the menu above, without Get Info. Fills `info`
  /// with one source per overlay that has an item at the point, topmost first,
  /// for the host to compose with its own sources.
  app::MenuNode MapContextMenu(double x_pt, double y_pt, std::vector<GetInfoSource>* info);
  /// The sheet the last Get Info showed.
  const app::ItemInfoSheet& item_info() const { return item_info_; }
  /// Shows `sheet` in the Get Info window.
  void ShowItemInfo(app::ItemInfoSheet sheet);
  /// Makes `overlay` current in its editor, raised to the top of the stack,
  /// then runs `select` (may be null). kUnsupported when its type has no editor.
  Status EditItem(const std::shared_ptr<Overlay>& overlay, const std::function<void()>& select);
  /// Hit-tests the overlay stack under the cursor, in points; a change of
  /// hover sets the status bar feedback to the hit's hint (or clears it).
  void OverlayHover(double x_pt, double y_pt);
  void OverlayHoverExit();
  /// Offer a key to the overlay stack while editing; true when it was used.
  bool OverlayKeyDown(const KeyEvent& e);
  /// The road graph routes follow, from `routing.graph` and `routing.rules`;
  /// null when `routing.graph` is unset.
  const RoutePlanner* route_planner() const { return planner_.get(); }

  // MARK: Moving map
  /// One frame of the moving map: polls its feed and moves the view to follow
  /// the ship. `dt_s` is the time since the previous call. True when the map
  /// needs repainting. Does nothing while the moving map is off.
  bool TickMovingMap(double dt_s);
  /// The topmost moving map's driver, which feeds the ownship; null with none open.
  const MovingMapDriver* ownship_map() const;
  /// How many moving maps are open.
  size_t moving_map_count() const { return moving_maps_.size(); }
  /// Where the ship is, as the moving map last reported it; mode kNone while
  /// no moving map is open.
  const OwnshipState& ownship() const override { return ownship_; }

  /// Gives `overlay`, an open moving map, a new feed config and restarts that
  /// map's feed alone when it changed. False when `overlay` is not one.
  bool SetMovingMapFeed(const Overlay& overlay, const FeedConfig& config);
  /// The moving map the editor acts on: the edited one, else the topmost.
  DeskMovingMap* EditedMovingMap() const;
  /// Sets a window-wide `movingmap.*` follow setting, saves it and applies it.
  void SetMovingMapFlag(const std::string& key, bool on);
  /// Listen on or off for the edited live map (OS-D8); false for none or a replay.
  bool ToggleMovingMapListening();
  /// Snap to Road on or off for the edited map; false for none.
  bool ToggleMovingMapSnap();
  /// Asks the shell to show the Feed dialog for the edited map; false for none.
  bool OpenMovingMapFeed();
  /// The open NMEA connections the live moving maps share.
  FeedReceivers& feed_receivers() { return feed_receivers_; }

  /// The replay clock every replay map is placed at. Live maps ignore it.
  const ReplayClock& replay_clock() const { return replay_clock_; }
  /// The union of the open replay maps' [start, end]; false with none open.
  bool ReplayRange(double* start_s, double* end_s) const;
  /// Moves the clock to `t_s`, clamped to `ReplayRange`, and places every
  /// replay map there as a jump. Does nothing with no replay map open.
  void SeekReplay(double t_s);
  /// Starts or pauses the clock. Playing from the end starts again from the start.
  void SetReplayPlaying(bool playing);
  /// Sets the playing rate and saves it as `ownship.playback_rate`; values
  /// not above 0 are ignored.
  void SetReplayRate(double rate);
  /// Changes whenever the Ownship window's contents do: an ownship fix, a
  /// clock move, play or pause, the rate, or the replay range.
  uint64_t OwnshipPanelGeneration() const { return ownship_.generation + clock_generation_; }
  /// The Ownship window's contents, formatted in the `ownship.units` setting.
  OwnshipPanel ownship_panel() const;

  /// Rebinds every HostAware overlay so those drawn in authored pixels take
  /// the view's new display scale. Call where the overlay stack may be changed.
  void DisplayScaleChanged();

  // MARK: Undo
  /// The workspace's one history; every feature edit feeds it and Edit ▸
  /// Undo/Redo drive it. Cleared when a workspace is opened.
  app::UndoStack& undo() { return undo_; }
  const app::UndoStack& undo() const { return undo_; }

  /// The edited overlay's own history, which Edit ▸ Undo/Redo use while the
  /// workspace stack has nothing to undo (or redo). Null when not editing.
  app::EditTarget* EditedHistory() const;

  // MARK: Layers panel
  /// The stack as panel rows. Read where the overlay stack may be read.
  const LayersModel& layers() const { return layers_; }
  /// Changes whenever a row would read differently: an overlay added, removed,
  /// moved, made current, renamed, dirtied, shown, hidden or faded.
  uint64_t LayersGeneration() const { return layers_generation_; }
  /// Each changes one row through `layers()` and repaints; errors are returned, not reported.
  Status SetLayerVisible(size_t row, bool visible);
  Status SetLayerOpacity(size_t row, int percent);
  Status MoveLayer(size_t from, size_t to);
  Status SelectLayer(size_t row);

  // MARK: Layer manager
  /// The Sources view: the layer rows grouped by source.
  const SourcesModel& sources() const { return sources_; }
  /// Each changes the stack through `sources()` and repaints, as the layer setters do.
  Status SetSourceVisible(size_t source, bool visible);
  Status MoveSource(size_t from, size_t to);
  /// Makes the source's top layer current, so the source menu acts on it.
  Status SelectSource(size_t source);
  /// The right-click menus; they act on the current overlay and its source,
  /// so the shell selects the row first. Enabled per `commands().IsEnabled`.
  std::vector<MenuItem> LayerMenu() const { return menus_.ResolveLayout(LayerContextLayout()); }
  std::vector<MenuItem> SourceMenu() const { return menus_.ResolveLayout(SourceContextLayout()); }
  /// The right-click menu on a rule; it acts on the current rule (`SelectRule`).
  std::vector<MenuItem> RuleMenu() const { return menus_.ResolveLayout(RuleContextLayout()); }
  /// The Properties sheet last asked for (layers.properties, layers.source.properties).
  const std::string& properties_title() const { return properties_title_; }
  const std::vector<PropertyRow>& properties() const { return properties_; }
  /// Opens Properties on the current layer at `tab`. When the shell hosts the
  /// tabs it also opens the General model and, for a feature layer, the style
  /// and fields models over the layer. kNotFound without a current layer.
  Status OpenLayerProperties(PropertiesTab tab);
  /// The tabs Properties shows, in order: Source alone for a source, or for a
  /// shell without tabs; for a layer General, Display (a layer with opacity
  /// or features), and for a feature layer Symbology, Labels, Fields,
  /// Selection and Definition Query.
  std::vector<PropertiesTab> PropertiesTabs() const;
  /// The tab Properties opens at.
  PropertiesTab properties_tab() const { return properties_tab_; }
  /// Null unless Properties is open on a layer in a shell that hosts the tabs
  /// (and, for the last three, the layer has those settings).
  const std::shared_ptr<LayerGeneralModel>& layer_general() const { return general_; }
  const std::shared_ptr<LayerDisplayModel>& layer_display() const { return display_; }
  const std::shared_ptr<LayerSelectionModel>& layer_selection() const { return selection_; }
  /// The Definition Query tab's builder.
  const std::shared_ptr<QueryBuilderModel>& layer_query() const { return query_; }
  /// True when a tab has unapplied changes.
  bool LayerPropertiesDirty() const;
  /// Applies each dirty tab: General, Display, then Symbology and Labels,
  /// then Fields (ask about `LayerFieldsLoss()` first), Selection and
  /// Definition Query. Stops at the first error.
  Status ApplyLayerProperties();
  /// Every tab back to the layer's current settings.
  Status RevertLayerProperties();
  /// Discards the tabs' models; unapplied changes are lost.
  void CloseLayerProperties();
  /// Centres the map on `box` at the scale that just shows it; a point keeps the scale.
  void ZoomTo(const GeoRect& box);

  // MARK: Style rules
  /// Rules are addressed as rows of `layers().Rows()[layer_row].rules`, top-drawn
  /// first. Each edit goes through the undo stack, dirties the layer and repaints.
  /// Makes the layer current and the rule the one the rule menu acts on.
  Status SelectRule(size_t layer_row, size_t rule_row);
  /// The current rule as a row of the current layer's rules; -1 for none.
  int CurrentRule() const;
  /// Adds a rule drawn above the layer's others and makes it current.
  Status AddRule(size_t layer_row, const std::string& name, const std::string& type);
  /// Copies a rule directly above itself and makes the copy current.
  Status DuplicateRule(size_t layer_row, size_t rule_row);
  Status RenameRule(size_t layer_row, size_t rule_row, const std::string& name);
  Status SetRuleType(size_t layer_row, size_t rule_row, const std::string& type);
  Status SetRuleShown(size_t layer_row, size_t rule_row, bool shown);
  /// Shows or hides sublayer row `sub` of the layer (`LayerRow::sublayers`)
  /// and every leaf beneath it, then repaints. Not undoable: it is a view
  /// setting, like the layer's own check box.
  Status SetSublayerShown(size_t layer_row, size_t sub, bool shown);
  Status MoveRule(size_t layer_row, size_t from, size_t to);
  Status DeleteRule(size_t layer_row, size_t rule_row);
  /// Copies a line rule beneath itself as its casing (`StyleRulesModel::AddCasing`)
  /// and makes the casing current.
  Status AddRuleCasing(size_t layer_row, size_t rule_row);
  /// Replaces the layer's style with the style.json at `path`, keeping the
  /// layer's per-feature overrides; one undoable "Import Style".
  Status ImportStyle(size_t layer_row, const std::string& path);
  /// Writes the layer's style to `path` as a style.json (`ExportFeatureStyleJson`).
  Status ExportStyle(size_t layer_row, const std::string& path) const;
  /// A query builder over the current rule's filter, shown by the shell. A
  /// generated rule's geometry guard (`SplitRuleFilter`) is kept out of the
  /// builder and put back on apply. kNotFound without a current rule.
  Status OpenRuleFilter();
  /// Null when the rule filter builder is not open, or its layer has closed.
  const std::shared_ptr<QueryBuilderModel>& rule_filter() const { return rule_filter_; }
  /// The rule the filter builder edits; "" when it is not open.
  const std::string& rule_filter_rule() const { return rule_filter_id_; }
  /// Writes the builder's expression as the rule's filter. kNotFound when the
  /// rule was renamed, deleted or its layer closed meanwhile.
  Status ApplyRuleFilter();
  void CloseRuleFilter();
  /// The style pages over the current rule. kNotFound without a current rule.
  Status OpenRuleStyle();
  /// Null when the rule style pages are not open, or their layer has closed.
  const std::shared_ptr<RuleStyleModel>& rule_style() const { return rule_style_; }
  /// Writes the draft to the rule as one undoable edit. kNotFound when the
  /// rule was renamed or deleted meanwhile.
  Status ApplyRuleStyle();
  Status RevertRuleStyle();
  void CloseRuleStyle();

  // MARK: Feature form and attribute table
  /// The editable feature layer behind `overlay`: a feature overlay's layer,
  /// or a point set through `PointsFeatureLayer`. Null for any other overlay.
  static std::shared_ptr<IEditableFeatureLayer> FeatureLayerOf(const std::shared_ptr<Overlay>& overlay);
  /// The feature selected in `overlay` (a point, for a point set); 0 = none.
  static int64_t SelectedFeatureOf(const Overlay& overlay);
  /// Selects feature `id` in `overlay`. False for an overlay with no features.
  static bool SelectFeatureIn(Overlay& overlay, int64_t id);
  /// Opens the form on feature `id` of `overlay` and asks the shell to show it.
  Status EditFeature(const Overlay* overlay, int64_t id);
  /// The form on the current overlay's selected feature. kNotFound without one.
  Status EditSelectedFeature();
  /// The table over the current overlay, shown by the shell. kNotFound when
  /// the current overlay has no features.
  Status OpenAttributeTable();
  /// Null when no form or table is open, or its overlay has closed.
  const std::shared_ptr<FeatureFormModel>& feature_form() const { return form_; }
  const std::shared_ptr<AttributeTableModel>& attribute_table() const { return table_; }
  /// Writes the form, dirties its overlay, reloads the table and repaints.
  Status ApplyFeatureForm();
  void CloseFeatureForm();
  void CloseAttributeTable();
  /// Selects the table row's feature on the map and repaints.
  Status SelectTableRow(size_t row);
  /// The table row of its overlay's selected feature; -1 for none.
  int SelectedTableRow() const;
  /// Opens the form on the table row's feature.
  Status EditTableRow(size_t row);
  /// Select by Attributes over the current feature layer, shown by the shell.
  /// kNotFound when the current overlay is not a feature layer.
  Status OpenSelectByAttributes();
  /// Null when Select by Attributes is not open, or its overlay has closed.
  const std::shared_ptr<QueryBuilderModel>& select_query() const { return select_query_; }
  /// Selects the features the query matches among those the layer shows,
  /// combined with the current selection as `method` says, and repaints. The
  /// dialog stays open. `selected` receives the selection's new size.
  Status ApplySelectByAttributes(SelectionMethod method, size_t* selected = nullptr);
  void CloseSelectByAttributes();
  /// Deselects every feature of the current layer and repaints.
  Status ClearSelection();
  /// The style dialog over the current feature overlay's layer style; in a
  /// shell that hosts the Properties tabs, Properties at Symbology.
  /// kNotFound when the current overlay is not a feature overlay.
  Status OpenLayerStyle();
  /// The style dialog over the selected feature's own symbol.
  Status StyleSelectedFeature();
  /// Export Selection: writes the current feature layer's selected features
  /// to a GeoPackage. A list offers a new file (save panel), an existing one
  /// (open panel) and each GeoPackage already open; an existing file then
  /// offers a new layer or an append to each table of the same schema. The
  /// table written does not open; the status bar names it.
  Status ExportSelection();
  /// Null when no style dialog is open, or its overlay has closed.
  const std::shared_ptr<LayerStyleModel>& layer_style() const { return style_; }
  /// Writes the draft style to its overlay, dirties it and repaints.
  Status ApplyLayerStyle();
  void CloseLayerStyle();
  /// The Layer Fields dialog over the current feature overlay; in a shell
  /// that hosts the Properties tabs, Properties at Fields. kNotFound when the
  /// current overlay is not a feature overlay.
  Status OpenLayerFields();
  /// Null when no Layer Fields dialog is open, or its overlay has closed.
  const std::shared_ptr<LayerFieldsModel>& layer_fields() const { return fields_; }
  /// What applying the draft would lose, and what in the layer's style it
  /// would break, as sentences; "" when nothing. The shell asks before
  /// applying when it is not empty.
  std::string LayerFieldsLoss() const;
  /// Changes the layer's fields, dirties its overlay, closes its form and
  /// style dialog (they name the old fields; a style tab of Properties is
  /// reopened instead), reloads its table and repaints.
  Status ApplyLayerFields();
  void CloseLayerFields();
  /// A fresh New Layer dialog, shown by the shell. A non-empty `package`
  /// starts it adding a table to that GeoPackage.
  void OpenNewLayer(const std::string& package = std::string());
  const std::shared_ptr<NewLayerModel>& new_layer() const { return new_layer_; }
  /// Creates the dialog's empty layer, opens it as the current overlay and
  /// closes the dialog: a new file, a table added to a GeoPackage, or an
  /// untitled layer. kInvalidArg when a new file would replace one open in the stack.
  Status CreateNewLayer();
  void CloseNewLayer();
  /// Changes whenever a feature dialog (form, table, style, fields, new
  /// layer, Properties, Select by Attributes) is opened, closed or reloaded.
  uint64_t FeatureViewsGeneration() const { return feature_views_gen_; }

  // MARK: Route elevation profile
  /// Profiles the route being edited, else the current overlay when it is a
  /// route, and asks the shell to show the window. kNotFound without a route
  /// of two or more waypoints (also reported through the shell).
  Status OpenRouteProfile();
  void CloseRouteProfile();
  /// The shell reports whether the layers panel is showing; it is the
  /// checked state of the `overlay.layers_panel` toggle.
  void SetLayersShown(bool shown) { layers_shown_ = shown; }
  bool layers_shown() const { return layers_shown_; }
  bool RouteProfileOpen() const { return profile_open_; }
  /// Re-samples when the route's path, the elevation data or the profile
  /// settings (`analysis.units`, `analysis.profile_samples`) changed; true
  /// when the chart changed. A closed route leaves a message in the chart.
  bool UpdateRouteProfile();
  const ProfileChart& route_profile() const { return profile_; }
  /// "Terrain Profile — <route name>".
  const std::string& route_profile_title() const { return profile_title_; }

  // MARK: Route key
  /// Rebuilds the route key from the current route (the route being edited,
  /// else the current overlay when it is a route), its profile, the rules in
  /// force and the base map style's legend. True when the key changed.
  bool UpdateRouteKey();
  /// The key as of the last `UpdateRouteKey`.
  const RouteKeyModel& route_key() const { return route_key_; }
  /// Moves a row's slider for the key's profile, keeps it in the user
  /// settings and replans every route planned on that profile.
  Status SetRouteKeyStop(size_t group, size_t row, int stop);
  /// Clears the key's profile's slider positions and replans as above.
  Status ResetRouteKey();
  /// Sets the key's route's `route_coloring` property. kUnsupported for
  /// Slope when the road graph has no heights, with the key's reason.
  Status SetRouteKeyColoring(RouteColoring coloring);
  /// True while a waypoint drag on the edited route waits on a leg query
  /// or has one to start (`RouteEditSession::drag_replan_pending`).
  bool RouteDragPending() const;
  /// Asks the shell to show the Route Key window, or to hide it when it is showing.
  void ToggleRouteKey();
  /// The shell reports whether the Route Key window is showing.
  void SetRouteKeyShown(bool shown) { route_key_shown_ = shown; }
  bool route_key_shown() const { return route_key_shown_; }
  /// Advances the edited route's live drag (`RouteEditSession::PollDrag`)
  /// and requests a redraw when its preview changed. True when it did.
  /// Call on the UI thread with the overlay stack held.
  bool PollRouteDrag();

  // MARK: Workspace
  /// The window's state now. Writes the overlay configuration through
  /// `OverlaySession::SaveConfiguration("workspace")`.
  Workspace CaptureWorkspace();
  /// Replaces the window's state: closes every overlay (a cancel stops the
  /// restore), then restores catalog, group, camera, product, overlays and
  /// editor. Missing parts (a catalog that will not open, an overlay type
  /// that is gone) are skipped and listed in `warnings()`.
  app::FlowResult ApplyWorkspace(const Workspace& w);
  app::FlowResult SaveWorkspace(const std::string& path);
  app::FlowResult OpenWorkspace(const std::string& path);

  // MARK: Options
  /// A fresh options model over the registered types and current settings.
  std::shared_ptr<OptionsModel> OverlayOptions() const;
  /// Applies `model` to the settings, the user settings (when set) and every
  /// open overlay, then repaints. Rejections go to `warnings()`.
  Status ApplyOverlayOptions(OptionsModel& model);
  /// A fresh Map ▸ Options model over the map groups and current settings.
  std::shared_ptr<OptionsModel> MapOptions() const;
  /// Applies `model` like `ApplyOverlayOptions`, then bumps
  /// `MapStyleGeneration()` so the base map is drawn afresh. A changed tile
  /// profile or config is reported by `TakeOsmTileFilesChange`.
  Status ApplyMapOptions(OptionsModel& model);
  /// Adds the options of a map group, replacing any source for the same group.
  void RegisterMapOptions(MapOptionsSource source);
  /// Pushes the settings' map options into the renderers, takes the saved
  /// playback rate and bumps `MapStyleGeneration()`. Call after loading or replacing the settings.
  void SettingsLoaded();
  /// Changes whenever map options change what a base map looks like.
  uint64_t MapStyleGeneration() const { return map_style_gen_; }
  /// How much larger than designed the vector charts' symbology draws
  /// (View ▸ Larger / Smaller Chart Symbols), [0.2, 8]; 1 is as designed.
  double SymbolScale() const { return symbol_scale_; }
  /// Sets the symbol scale, clamped, and keeps it in the user settings.
  void SetSymbolScale(double scale);
  /// Where applied options and the recent overlays persist. Null (the
  /// default) keeps them in memory. Setting a store reads its recent list.
  void SetUserSettings(UserSettings* user);
  UserSettings* user_settings() const { return user_settings_; }
  /// The window's settings.
  const Settings& settings() const { return settings_; }

  // MARK: Recent overlays
  /// A file overlay opened earlier: its type and file path, without a layer.
  struct RecentOverlay {
    app::TypeId type;
    std::string path;
    bool operator==(const RecentOverlay& o) const { return type == o.type && path == o.path; }
  };
  /// The File ▸ Recent Overlay list, most recent first, at most `kMaxRecentOverlays`.
  static constexpr size_t kMaxRecentOverlays = 5;
  const std::vector<RecentOverlay>& recent_overlays() const { return recent_; }

  // MARK: Status
  StatusBar CurrentStatus() const;
  /// Warnings since the last ClearWarnings; each was also logged.
  const std::vector<std::string>& warnings() const { return warnings_; }
  void ClearWarnings() { warnings_.clear(); }

 private:
  class ShellTap;
  class StackHook;

  void RegisterStaticCommands();
  void RegisterCatalogCommands();
  /// Opens or creates the catalog file at `path`.
  Status UseCatalogFile(const std::string& path, bool create);
  /// Writes the scan list to the catalog.
  Status SaveScanRoots(const std::vector<std::string>& roots);
  void Recenter();
  /// Moves the camera by fractions of the surface: (0.5, 0) brings the point
  /// half a screen to the right into the centre.
  void PanScreens(double fx, double fy);
  /// Turns the chart clockwise by `degrees` about the surface centre.
  void RotateChart(double degrees);
  void RegisterGroupCommands();
  void RegisterProjectionCommands();
  void RegisterOverlayTypeCommands();
  /// `tools.run.<id>` for every registered tool.
  void RegisterToolCommands();
  void RegisterInstanceCommands();
  /// One `file.recent.<n>` command per recent overlay.
  void RegisterRecentCommands();
  /// Moves `o`'s file to the top of the recent list and stores the list.
  void NoteRecent(Overlay& o);
  /// Opens recent entry `i`; an entry that fails to open leaves the list.
  void OpenRecent(size_t i);
  void StoreRecent();
  /// Recomputes the feedback text and tool tip from the three hover hints.
  void ComposeHoverHint();
  /// Asks the edited overlay what a press at `e` would do.
  void UpdateEditHint(const MouseEvent& e);
  void SetOverlayHint(const app::HintText& hint);
  void RegisterEditorCommands();
  void RebuildMenus();
  /// The file overlay File ▸ Save/Close act on: the current overlay when it
  /// is a file overlay. Null otherwise.
  Overlay* FileTarget() const;
  void ApplyGroupToView();
  /// Reopens the elevation sources from the catalog and rebinds every
  /// HostAware overlay, which opens its own through OverlayHost::OpenElevation.
  void ResolveElevation();
  /// Connects an overlay joining the stack to this window: the host services
  /// for a HostAware overlay, and the road graph and routing settings for a
  /// route. Returns the overlay's HostStatus (e.g. it needs elevation data).
  Status BindOverlay(Overlay& overlay);
  /// Calls SetHost again on every HostAware overlay after a host service's
  /// answer changed (elevation data, display scale).
  void RebindHosts();
  /// Reopens the route planner when the routing settings changed and hands
  /// it to every open route.
  void ResolveRoutePlanner();
  /// The route the key speaks for; null with none.
  RouteOverlay* KeyRoute() const;
  /// Hands the key's slider positions to the planner and replans every
  /// route whose plan was priced with `profile`, the way it was planned.
  void RouteAdjustmentsChanged(const std::string& profile);
  /// Starts driving a moving map overlay that joined the stack.
  void AttachMovingMap(Overlay& overlay);
  /// The demo feed's path: the first planned route's roads, else its waypoints.
  std::vector<GeoPoint> MovingMapDemoPath() const;
  /// The routing graph as a road network for snapping; null without one.
  std::shared_ptr<const IRoadNetwork> MovingMapRoads();
  /// Stops and drops the driver of a moving map leaving the stack.
  void DetachMovingMap(const Overlay& overlay);
  /// The topmost moving map's driver, or null.
  MovingMapDriver* OwnshipDriver() const;
  /// Re-applies the follow, symbol and playback settings to every moving map.
  /// Feeds are left running: the Options page holds only the default feed.
  void MovingMapOptionsChanged();
  /// Restarts `d`'s feed from its map's config, keeping a replay at the clock.
  void RestartMovingMap(MovingMapDriver& d);
  /// Points the ownship at the topmost moving map when that changed (or at
  /// nothing), taking that map's last fix if it has one.
  void SyncOwnship();
  /// Takes `step`'s fix into the ownship state.
  void UpdateOwnship(const MovingMapStep& step);
  /// Closes a form, table, style or fields dialog on `overlay`, which is leaving the stack.
  void DropFeatureViews(const Overlay& overlay);
  /// Logs `s` and reports it through the shell.
  app::FlowResult Report(const Status& s);
  /// The source holding the current overlay, as a `sources()` row; -1 for none.
  int CurrentSource(const std::vector<SourceRow>& rows) const;
  /// The current source's overlays, top first.
  std::vector<std::shared_ptr<Overlay>> CurrentSourceOverlays() const;
  void RegisterLayerManagerCommands();
  void RegisterRuleCommands();
  /// The feature overlay at layer row `layer_row`; kNotFound for another overlay.
  Status RuleLayer(size_t layer_row, std::shared_ptr<FeatureOverlay>* out) const;
  /// The layer row of the current overlay; -1 for none.
  int CurrentLayerRow() const;
  /// Follows a change to `overlay`'s rules: the rows, an unedited style dialog, the map.
  void RulesChanged(FeatureOverlay& overlay);
  /// True while Properties holds the style or fields model as its tabs.
  bool PropertiesOwnsStyle() const;
  bool PropertiesOwnsFields() const;
  /// Reopens the style model over Properties' layer, after its fields changed.
  void ReopenPropertiesStyle();
  /// Logs a warning at the caller's location and keeps it for `warnings()`.
  void Warn(std::string w, const char* file = __builtin_FILE(), int line = __builtin_LINE());

  DeskShell& shell_;
  Settings& settings_;
  MapGroups groups_;
  std::unique_ptr<ShellTap> tap_;
  app::OverlayTypeRegistry types_;
  ToolRegistry tools_;
  /// Registers into `types_` and `tools_`, so it is declared after them.
  std::unique_ptr<PackageManager> packages_;
  /// Declared before the stack so it outlives every overlay that feeds it.
  app::UndoStack undo_;
  class OverlayHostImpl;
  /// The services handed to HostAware overlays; outlives the stack.
  std::unique_ptr<OverlayHostImpl> host_;
  OverlayManager overlays_;
  std::unique_ptr<app::OverlaySession> session_;
  std::unique_ptr<app::EditorManager> editors_;
  std::unique_ptr<app::PickSession> pick_;
  std::unique_ptr<StackHook> stack_hook_;
  LayersModel layers_{overlays_};
  SourcesModel sources_{overlays_};
  StyleRulesModel rules_{undo_, [this](FeatureOverlay& o) { RulesChanged(o); }};
  /// The current rule, by layer and name.
  const Overlay* rule_overlay_ = nullptr;
  std::string rule_id_;
  std::shared_ptr<QueryBuilderModel> rule_filter_;
  std::string rule_filter_id_;
  std::string rule_filter_guard_;  ///< the rule's geometry guard, kept out of the builder
  std::shared_ptr<RuleStyleModel> rule_style_;
  app::ItemInfoSheet item_info_;
  std::string properties_title_;
  std::vector<PropertyRow> properties_;
  PropertiesTab properties_tab_ = PropertiesTab::kSource;
  /// The layer Properties is open on; null for a source or when closed.
  const Overlay* properties_overlay_ = nullptr;
  std::shared_ptr<LayerGeneralModel> general_;
  std::shared_ptr<LayerDisplayModel> display_;
  std::shared_ptr<LayerSelectionModel> selection_;
  std::shared_ptr<QueryBuilderModel> query_;
  std::shared_ptr<QueryBuilderModel> select_query_;
  std::optional<TileZoom> base_tile_zoom_;
  uint64_t layers_generation_ = 0;
  std::shared_ptr<FeatureFormModel> form_;
  std::shared_ptr<AttributeTableModel> table_;
  std::shared_ptr<LayerStyleModel> style_;
  std::shared_ptr<LayerFieldsModel> fields_;
  std::shared_ptr<NewLayerModel> new_layer_;
  uint64_t feature_views_gen_ = 0;
  CommandRegistry commands_;
  MenuModel menus_;
  std::unique_ptr<view::MapView> view_;
  view::Lens lens_;

  std::shared_ptr<Catalog> catalog_;
  std::string catalog_path_;
  std::vector<const MapGroup*> available_;
  std::string group_id_;
  std::optional<MenuSpec> editor_menu_;
  std::vector<std::string> warnings_;
  UserSettings* user_settings_ = nullptr;
  std::vector<RecentOverlay> recent_;
  std::vector<MapOptionsSource> map_options_;
  /// Overlay-page sections the Desk acts on, keyed by type id.
  std::vector<MapOptionsSource> overlay_options_;
  uint64_t map_style_gen_ = 0;
  double symbol_scale_ = 1.0;
  std::unique_ptr<CatalogBuild> build_;
  bool build_had_data_ = false;
  /// Where the camera was when `RescanIfEmptied` started the build.
  std::optional<view::Viewport> rescan_view_;
  std::unique_ptr<EncImportJob> enc_import_;
  std::unique_ptr<OsmTileBuild> osm_tiles_;
  int osm_tiles_landed_ = 0;  ///< sets of the running tile build already refreshed
  /// Starts the tile build for `tasks`; nothing when it is empty.
  void StartOsmTiles(std::vector<OsmTileTask> tasks);
  /// Tells scans which profile and config names derived sets should record.
  void SyncOsmTileProfileNames();
  bool osm_tile_files_changed_ = false;
  pack::PackDefaults pack_defaults_;
  std::shared_ptr<PackBuilderModel> pack_builder_;
  struct PackSession;
  std::unique_ptr<PackSession> pack_session_;
  bool dark_appearance_ = false;
  /// Sets `osm.style` to the session pack's light or dark style and redraws.
  void ApplyPackStyle();
  /// Opens the session pack's feature layers read-only; failures go to the pack's problems.
  void OpenPackLayers();
  ToolConfig tool_config_;
  std::string import_summary_;  ///< a finished import's lines, shown with its rescan
  std::shared_ptr<IElevationSource> elevation_;
  std::unique_ptr<IElevationSource> pointer_elevation_;  ///< the UI thread's own cells
  std::string elevation_dted_dir_;                ///< what OverlayHost::OpenElevation opens
  std::vector<std::string> elevation_lidar_dirs_;
  std::string feedback_;
  // Hover feedback, by precedence: the edited overlay's action, the overlay
  // hit, the base map.
  std::string edit_hint_;
  app::HintText overlay_hint_;
  app::HintText map_hint_;
  std::string tool_tip_;
  std::unique_ptr<RoutePlanner> planner_;
  RouteKeyModel route_key_;
  /// The base map style the key's legend comes from, and what it was read from.
  std::shared_ptr<const MapLibreStyleEngine> key_style_;
  std::string key_style_path_;
  uint64_t key_style_gen_ = 0;
  FeedReceivers feed_receivers_;  ///< before `moving_maps_`, which subscribe to it
  std::vector<std::unique_ptr<MovingMapDriver>> moving_maps_;  ///< one per open moving map
  OwnshipState ownship_;
  ReplayClock replay_clock_;
  uint64_t clock_generation_ = 0;  ///< bumped by every change to the clock or its range
  std::shared_ptr<const IRoadNetwork> moving_map_roads_;  ///< over `moving_map_graph_`
  const void* moving_map_graph_ = nullptr;
  std::unique_ptr<DeskSearch> search_;
  WebLayerConnection web_;
  std::optional<std::string> planner_paths_;
  uint64_t elevation_gen_ = 0;  ///< bumped whenever `pointer_elevation_` is reopened
  bool profile_open_ = false;
  bool layers_shown_ = false;
  bool route_key_shown_ = false;
  std::weak_ptr<Overlay> profile_route_;
  std::string profile_key_;  ///< what the chart was last sampled from
  std::string profile_title_;
  ProfileChart profile_;
};

}  // namespace desk
}  // namespace fv
