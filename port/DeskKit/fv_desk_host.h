// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_desk_host.h — the one object a native shell drives.
///
/// `DeskHost` owns a `Desk`, its settings, a shell that queues what the core
/// tells the UI, and the render worker. The interface is plain values (doubles,
/// strings, a pixel pointer) so a Swift, GTK or WinUI shell calls it directly;
/// this header includes nothing but the standard library. Single-threaded
/// apart from the render worker: call every method from the UI thread.
///
/// A shell calls `Tick()` once per display refresh, redraws when it says so,
/// and paints the last frame through `Placement()` so a gesture moves the
/// picture before the next frame is ready.
///
/// The worker draws the base map, keeps it while the view is unchanged, and
/// draws the overlay stack over a copy while holding a stack lock. `Execute`
/// takes that lock, so a command never runs against an overlay being drawn.
/// A newer view stops the worker between map frames; a newer view or an
/// overlay change stops it between overlays, so the lock waits for at most
/// one overlay.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#if __has_include(<swift/bridging>)
#include <swift/bridging>
#else
#define SWIFT_SHARED_REFERENCE(_retain, _release)
#define SWIFT_RETURNS_RETAINED
#endif

namespace fv {
namespace desk {
class DeskHost;
}  // namespace desk
}  // namespace fv

/// Reference counting for Swift's import of `DeskHost` as a class.
void fv_desk_host_retain(fv::desk::DeskHost* host);
void fv_desk_host_release(fv::desk::DeskHost* host);

namespace fv {
namespace desk {

/// What changed since the previous `Tick()`.
struct HostTick {
  bool new_frame = false;        ///< a newer frame is available
  bool redraw = false;           ///< the widget should repaint
  bool status_changed = false;   ///< the status bar text or the hover tool tip changed
  bool menus_changed = false;    ///< rebuild the menu bar and toolbar
  bool catalog_changed = false;  ///< a different catalog file is open
  bool job_changed = false;      ///< a background job started, progressed or ended
  bool options_requested = false;  ///< show an options dialog; see TakeOptionsRequest
  bool sources_requested = false;  ///< show Map Data Sources; see TakeSourcesRequest
  bool profile_requested = false;  ///< show the route profile; see TakeRouteProfileRequest
  bool profile_changed = false;    ///< the route profile was re-sampled; lay it out again
  bool layers_requested = false;   ///< show the layers panel; see TakeLayersRequest
  bool layers_hide_requested = false;  ///< hide the layers panel; see TakeLayersHideRequest
  bool layers_changed = false;     ///< the layer rows changed; reload the panel
  bool find_requested = false;     ///< show the Find dialog; see TakeFindRequest
  bool web_requested = false;      ///< show Add Web Layer; see TakeAddWebLayerRequest
  bool web_changed = false;        ///< a web connection finished; re-read its rows and status
  bool form_requested = false;     ///< show the feature form; see TakeFeatureFormRequest
  bool table_requested = false;    ///< show the attribute table; see TakeAttributeTableRequest
  bool style_requested = false;    ///< show the style dialog; see TakeLayerStyleRequest
  bool fields_requested = false;   ///< show Layer Fields; see TakeLayerFieldsRequest
  bool new_layer_requested = false;  ///< show New Layer; see TakeNewLayerRequest
  bool properties_requested = false;  ///< show Properties; see TakeLayerPropertiesRequest
  bool info_requested = false;  ///< show Get Info; see TakeItemInfoRequest
  bool select_requested = false;  ///< show Select by Attributes; see TakeSelectByAttributesRequest
  bool add_rule_requested = false;     ///< ask for a new rule; see TakeAddRuleRequest
  bool rule_rename_requested = false;  ///< edit the current rule's name; see TakeRuleRenameRequest
  bool rule_type_requested = false;    ///< ask for a rule type; see TakeRuleTypeRequest
  bool rule_filter_requested = false;  ///< show the rule filter builder; see TakeRuleFilterRequest
  bool rule_style_requested = false;   ///< show the rule style pages; see TakeRuleStyleRequest
  bool overlay_manager_requested = false;  ///< show the Overlay Manager; see TakeOverlayManagerRequest
  bool pack_builder_requested = false;  ///< show Build Pippin Pack; see TakePackBuilderRequest
  /// The pack job, its offers or a running build changed; re-read the pack builder.
  bool pack_builder_changed = false;
  bool open_pack_requested = false;  ///< ask for a pack to open; see TakeOpenPackRequest
  /// A pack session opened or closed; re-read PackSessionName for the title.
  bool pack_session_changed = false;
  /// A feature dialog (form, table, style, fields, new layer) opened, closed
  /// or reloaded, or the table's selection moved; re-read them (a closed one
  /// reads as not open).
  bool features_changed = false;
  bool ownship_requested = false;  ///< show the Ownship window; see TakeOwnshipRequest
  /// The Ownship window's contents changed: a fix, a clock move, play or
  /// pause, the rate or the replay range. Re-read `DeskHost::OwnshipPanel`.
  bool ownship_changed = false;
  bool lens_frame = false;  ///< a newer magnifier frame is available
  bool route_key_requested = false;  ///< show the Route Key window; see TakeRouteKeyRequest
  /// Hide the Route Key window; see TakeRouteKeyHideRequest.
  bool route_key_hide_requested = false;
};

/// The Ownship window's contents, formatted (`desk::OwnshipPanel`). A
/// read-out that is not known is "—".
struct HostOwnshipPanel {
  int mode = 0;  ///< 0 none (no moving map open), 1 live, 2 replay
  std::string status;  ///< "No moving map", "Live" or "Replay"
  std::string source;  ///< the ownship map's name
  std::string time;
  std::string position;
  std::string altitude;
  std::string heading;
  bool heading_derived = false;  ///< show the heading as derived, not reported
  std::string speed;
  bool clock_enabled = false;  ///< a replay map is open: the time row works
  double clock_s = 0.0;  ///< seconds since 1970-01-01 UTC
  double start_s = 0.0;  ///< slider range
  double end_s = 0.0;
  std::string clock_text;  ///< "14:03:22", "" when disabled
  bool playing = false;
  int rate_index = -1;  ///< into OwnshipRateLabel; -1 when the rate is not offered
  std::string rate_label;  ///< "10×", the current rate
};

/// Shortcut modifier bits (`fv::desk::Modifier`). Primary is Command on
/// macOS and Ctrl elsewhere; Control is the macOS Control key.
enum HostModifier : unsigned {
  kHostPrimary = 1u << 0,
  kHostShift = 1u << 1,
  kHostAlt = 1u << 2,
  kHostControl = 1u << 3,
};

enum HostMenuKind : int {
  kMenuTop = 0,        ///< a menu-bar title
  kMenuSubmenu = 1,    ///< a submenu title
  kMenuCommand = 2,    ///< an item that executes `id`
  kMenuSeparator = 3,
};

/// One entry of the menu bar or toolbar, flattened in preorder: the entries
/// of a menu or submenu follow it at `depth + 1`.
struct HostMenuEntry {
  HostMenuKind kind = kMenuSeparator;
  int depth = 0;
  std::string id;          ///< menu id ("file", "editor") or command id
  std::string label;
  std::string icon;        ///< symbolic name; the shell maps it to art
  std::string key;         ///< "S", "=", "PageUp"…; "" for no shortcut
  unsigned modifiers = 0;  ///< HostModifier bits
  bool checkable = false;  ///< shows a checked state (a toggle or radio item)
};

/// A question the core is asking the user (fvkit's AppShell and DeskShell).
enum HostRequestKind : int {
  kRequestNone = 0,
  kRequestAskSave = 1,          ///< save `title`? answer 0 save, 1 discard, 2 cancel
  kRequestChooseOpen = 2,       ///< files to open; items are filters
  kRequestChooseSave = 3,       ///< a file to save as; items are filters; index = filter
  kRequestChooseFromList = 4,   ///< one of the items; answer its index
  kRequestConfirmRevert = 5,    ///< revert `title`? answer 1 for yes
  kRequestChooseDirectory = 6,  ///< a directory; `title` is the prompt
};

struct HostRequest {
  HostRequestKind kind = kRequestNone;
  std::string title;
  std::string suggested_name;  ///< kRequestChooseSave
  std::string directory;       ///< where a file chooser starts; "" for the default
  bool multiple = false;       ///< kRequestChooseOpen may return several files
  int item_count = 0;          ///< filters or list rows
};

/// Called on the UI thread, inside the host call that raised the question.
/// The shell reads `PendingRequest()`, asks the user modally and answers with
/// `AnswerIndex` / `AnswerPath` before returning; no answer is a cancel.
using HostRequestFn = void (*)(void* context);

/// The two options dialogs (port/desktop-plan.md §1c).
enum HostOptionsKind : int {
  kOptionsMap = 0,      ///< Map ▸ Options
  kOptionsOverlay = 1,  ///< Overlay ▸ Options
  kOptionsFeed = 2,     ///< a moving map's Feed dialog
};

/// A field's control; the values match `fv::app::PropertyType`.
enum HostFieldType : int {
  kFieldBool = 0,    ///< value "true" / "false"
  kFieldInt = 1,
  kFieldDouble = 2,
  kFieldString = 3,
  kFieldColor = 4,   ///< value "#RRGGBBAA"
  kFieldChoice = 5,  ///< value is the index into the choices
  kFieldPath = 6,    ///< a file or directory; value is the path
  kFieldAction = 7,  ///< a button labelled `label`; `SetOptionValue` with any value runs it
};

/// One control of an options page. Values travel as text in the settings
/// spelling (except a choice, which is its index).
struct HostOptionsField {
  std::string key;
  std::string label;
  std::string section;  ///< the group title; may be empty
  std::string help;     ///< tooltip; may be empty
  HostFieldType type = kFieldBool;
  std::string value;
  bool changed = false;  ///< differs from the applied value
  double min = 0;        ///< kFieldInt / kFieldDouble; min == max is unbounded
  double max = 0;
  int choice_count = 0;    ///< kFieldChoice; labels from OptionsChoiceLabel
  bool directory = false;  ///< kFieldPath names a directory
  std::string path_patterns;  ///< kFieldPath file filters, "*.gpx;*.json"; "" = any
  /// kFieldPath: empty means a file shipped with the app; the row offers Default.
  bool shipped_default = false;
};

/// A button on an options page (`OptionsAction`).
struct HostOptionsAction {
  std::string command;
  std::string label;
  std::string help;
};

/// One package as the Overlay Manager lists it (`PackageInfo`, as text).
struct HostPackage {
  std::string id;
  std::string name;
  std::string version;
  std::string publisher;
  std::string license;
  std::string description;
  std::string location;   ///< "System", "User" or "Linked"
  std::string state;      ///< "Loaded", "Disabled", "Shadowed", "Failed", "Unavailable", "Not loaded"
  std::string reason;     ///< why it failed or is unavailable; "" otherwise
  std::string pending;    ///< what waits for the next launch ("Removed at relaunch"); "" for nothing
  std::string code_kinds; ///< "C library, Python"; "" when every entry is builtin
  std::string overlays;   ///< contributed overlay names, one per line
  std::string tools;      ///< contributed tool titles, one per line
  std::string dir;
  bool enabled = true;
  bool removable = false;  ///< a user or linked package not already pending removal
  std::string error;       ///< `InspectPackage` only: why the file is not a package
};

/// A text field of the pack job (`DeskHost::PackField`). A zoom is "" when unset.
enum HostPackField : int {
  kPackName = 0,
  kPackTiles = 1,       ///< the .mbtiles cut from, or the .osm.pbf tilemaker builds from
  kPackGraph = 2,       ///< the first road source (.osm.pbf, .osm or .fvroad)
  kPackStyleLight = 3,  ///< the job's light style; "" uses the bundled default (a build takes `osm.style`)
  kPackStyleDark = 4,   ///< the job's dark style; "" uses the bundled default (a build takes `osm.style_dark`)
  kPackRules = 5,       ///< bike-weights-city.json; "" uses the bundled default
  kPackTides = 6,       ///< optional NOAA tide table
  kPackMinZoom = 7,
  kPackMaxZoom = 8,
  kPackFieldCount = 9,
};

/// What an overlay does in the pack (`PackRole`).
enum HostPackRole : int {
  kPackNotInPack = 0,
  kPackLayerOn = 1,   ///< a layer, on when the pack is first opened
  kPackLayerOff = 2,  ///< a layer, off when the pack is first opened
  kPackPoints = 3,    ///< the pack's points
};

/// One row of the pack builder's feature overlay list (`DeskHost::PackOverlayAt`).
struct HostPackOverlay {
  std::string path;
  std::string table;  ///< GeoPackage table; "" for a whole file
  std::string label;  ///< the overlay's name, or the file name when it is not open
  int role = kPackNotInPack;  ///< a `HostPackRole`
  bool can_layer = false;
  bool can_points = false;
  bool open = true;  ///< false for a job entry whose overlay is not open
};

/// A pippin.ini settings page of the pack builder (`DeskHost::PackSettingsPageAt`).
struct HostPackPage {
  std::string id;
  std::string title;
  bool available = true;
  std::string note;  ///< why it is unavailable
};

/// One pippin.ini setting of the pack builder (`DeskHost::PackSettingAt`).
struct HostPackSetting {
  std::string key;  ///< dotted; pass to SetPackSetting / ResetPackSetting
  std::string label;
  std::string help;
  std::string unit;
  std::string kind;  ///< "bool", "int", "real", "string" or "choice"
  std::string text;  ///< the value as the control shows it; "" when unset
  bool set = true;   ///< false for an optional key left unset
  bool optional = false;
  bool overridden = false;  ///< differs from the pack's own value; Reset is meaningful
  bool has_min = false;
  bool has_max = false;
  double min = 0;
  double max = 0;
  std::string placeholder;  ///< an example value for an unset optional key
  /// For "choice": the values and their labels, one per line, in the same order.
  std::string choice_values;
  std::string choice_labels;
};

/// What an install did.
struct HostInstallOutcome {
  std::string error;  ///< "" on success
  std::string id;
  bool live = false;  ///< registered now; false: replaces the installed copy at the next launch
  std::string replaced_version;
};

/// Where the shown frame belongs under the live view, in points:
/// x' = a*x + c*y + tx, y' = b*x + d*y + ty. Invalid when there is nothing to
/// place (no frame, or no common ground).
struct FramePlacement {
  double a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
  bool valid = false;
};

/// The route profile's plot box, in points from the window's top-left.
struct HostChartBox {
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool valid = false;  ///< false: draw only `RouteProfileMessage()`, centred
};

class SWIFT_SHARED_REFERENCE(fv_desk_host_retain, fv_desk_host_release) DeskHost {
 public:
  /// A host with an empty catalog and a reference count of one. Registers
  /// fvkit's built-in raster formats.
  static DeskHost* Create() SWIFT_RETURNS_RETAINED;

  DeskHost(const DeskHost&) = delete;
  DeskHost& operator=(const DeskHost&) = delete;

  // MARK: Catalog and commands

  /// Opens a catalog database and centres the view on its data. A catalog
  /// left without coverage by a format upgrade is rescanned in the background;
  /// a folder that cannot be reached for that is reported by `TakeNotice`.
  /// Returns an empty string on success, else the error message.
  std::string OpenCatalog(const std::string& path);
  /// Opens the catalog a launch without one named starts with, at the last
  /// view: `LastCatalog()`, else the user's default catalog, which is created
  /// on first use with the base map shipped in the app data (`SetAppDataDir`).
  /// `default_path` is "" for `DefaultCatalogPath()`. When the last catalog is
  /// missing or does not open, the default one opens in its place and the
  /// message says so. Call after LoadSettings. Returns the first error
  /// message, or "".
  std::string OpenStartupCatalog(const std::string& default_path);
  std::string CatalogPath() const;
  /// The file name the window title shows: the current overlay's, else the
  /// topmost file overlay's; "unnamed.<ext>" before a first save; empty when
  /// no file overlay is open.
  std::string DocumentName() const;
  /// Moves the camera and chooses the product there (`Desk::GoTo`).
  void GoTo(double lat, double lon, double scale_denom);
  double CenterLat() const;
  double CenterLon() const;
  double ScaleDenom() const;
  /// The chart's clockwise turn in degrees, [0, 360); 0 is north up.
  double Rotation() const;
  /// Executes a DeskKit command by id; returns the error message or "".
  std::string Execute(const std::string& command_id);
  /// True when an overlay type opens `path` by its extension.
  bool OpensAsOverlay(const std::string& path) const;
  /// Opens an overlay file by its extension (`OverlaySession::OpenFile`).
  /// Returns the error message or ""; the error is also queued for `TakeError`.
  std::string OpenOverlayFile(const std::string& path);
  /// The next error the core reported through the shell, or "" when none.
  std::string TakeError();
  /// The next informational message, or "" when none.
  std::string TakeNotice();
  /// True once the app.quit command has closed every document.
  bool QuitRequested() const;

  // MARK: Menus and toolbar

  /// Changes whenever the menu bar or toolbar does.
  uint64_t MenuGeneration() const;
  /// The menu bar: File, Map, Overlay and, while an editor is active, its menu.
  int MenuEntryCount() const;
  HostMenuEntry MenuEntryAt(int index) const;
  /// The toolbar: commands with icons, and separators, all at depth 0.
  int ToolbarEntryCount() const;
  HostMenuEntry ToolbarEntryAt(int index) const;
  /// False for an unknown command.
  bool IsEnabled(const std::string& command_id) const;
  bool IsChecked(const std::string& command_id) const;

  // MARK: Questions

  /// Without a handler every question is answered as a cancel.
  void SetRequestHandler(HostRequestFn fn, void* context);
  HostRequest PendingRequest() const;
  /// A filter's label ("Peregrine Workspace (*.fvws)") or a list row.
  std::string RequestItemLabel(int index) const;
  /// A filter's pattern ("*.fvws", "*.a;*.b"); "" for a list row.
  std::string RequestItemPattern(int index) const;
  void AnswerIndex(int index);
  /// Adds a chosen file or directory; call once per file.
  void AnswerPath(const std::string& path);

  // MARK: Options dialogs

  /// The dialog the core asked to show since the last call (a HostOptionsKind),
  /// or -1. Its model stays open until `CloseOptions`.
  int TakeOptionsRequest();
  /// False until the dialog of `kind` was requested, and after it closed.
  bool OptionsOpen(int kind) const;
  int OptionsPageCount(int kind) const;
  /// The page the dialog should open on, or -1 for no preference.
  int OptionsInitialPage(int kind) const;
  std::string OptionsPageTitle(int kind, int page) const;
  std::string OptionsPageIcon(int kind, int page) const;
  /// The page's fields in section order.
  int OptionsFieldCount(int kind, int page) const;
  HostOptionsField OptionsFieldAt(int kind, int page, int field) const;
  std::string OptionsChoiceLabel(int kind, int page, int field, int choice) const;
  /// The buttons below the page; each runs its command through `Execute`,
  /// enabled while `IsEnabled(command)`.
  int OptionsActionCount(int kind, int page) const;
  HostOptionsAction OptionsActionAt(int kind, int page, int action) const;
  /// Parses `value` as the field's type and offers it to the page; the
  /// accepted value may be clamped (re-read the field). On a kFieldAction
  /// field it runs the action. Returns the error message, or "".
  std::string SetOptionValue(int kind, int page, const std::string& key,
                             const std::string& value);
  /// The page's fields back to their declared defaults (not yet applied).
  std::string ResetOptionsPage(int kind, int page);
  bool OptionsDirty(int kind) const;
  /// Writes the changes to the settings, the user settings file and the
  /// open overlays or the map renderer; the dialog stays open. Returns the
  /// error message, or "".
  std::string ApplyOptions(int kind);
  /// Every page back to its applied values.
  void RevertOptions(int kind);
  /// Discards the dialog's model (unapplied changes are lost).
  void CloseOptions(int kind);

  // MARK: Map Data Sources dialog

  /// True once after the core asked to show the Map Data Sources dialog.
  bool TakeSourcesRequest();
  /// The directories Generate Coverage scans, absolute (`Desk::ScanRoots`).
  int ScanRootCount() const;
  std::string ScanRootAt(int index) const;
  /// False when the directory does not exist now, such as an unmounted volume.
  bool ScanRootReachable(int index) const;
  /// Each returns the error message, or "".
  std::string AddScanRoot(const std::string& path);
  std::string RemoveScanRoot(const std::string& path);
  /// Removes all coverage and rescans every listed directory as a background job.
  std::string GenerateCoverage();

  // MARK: Find

  /// True once after the core asked to show the Find dialog (Map ▸ Go To / Find…).
  bool TakeFindRequest();
  /// Runs the search (`Desk::Search`) and keeps its rows; returns their count.
  /// A coordinate is the only row when the text parses as one.
  int Search(const std::string& text, bool map_view_only);
  /// Rows of the last `Search`, grouped Location, Overlays, Roads, Map.
  /// Out-of-range rows read as empty.
  int SearchRowCount() const;
  /// `SearchGroup` as an int: 0 Location, 1 Overlays, 2 Roads, 3 Map.
  int SearchRowGroup(int row) const;
  /// The group's heading ("Overlays").
  std::string SearchRowGroupTitle(int row) const;
  std::string SearchRowTitle(int row) const;
  /// The provider's description, e.g. "transportation_name · residential".
  std::string SearchRowDetail(int row) const;
  /// The overlay's name or the base map's series.
  std::string SearchRowSource(int row) const;
  /// Metres from the view centre at the time of the search.
  double SearchRowDistance(int row) const;
  /// `SearchRowDistance` as the dialog shows it (`FormatSearchDistance`).
  std::string SearchRowDistanceText(int row) const;
  double SearchRowLatitude(int row) const;
  double SearchRowLongitude(int row) const;
  /// One line for under the list: the count, and what could not be searched.
  std::string SearchStatus() const;
  /// Moves the map to a row of the last search (`Desk::GoToSearchRow`).
  void GoToSearchRow(int row);

  // MARK: Add Web Layer

  /// True once after the core asked to show the dialog (Overlay ▸ Add Web Layer…).
  bool TakeAddWebLayerRequest();
  /// Starts listing the layers of the service at `url` on a worker; the tick
  /// that sees it finish sets `web_changed`. The error message, or "".
  std::string WebConnect(const std::string& url);
  /// Stops a listing in progress (the dialog closed).
  void WebCancel();
  /// `WebConnectState` as an int: 0 idle, 1 connecting, 2 connected, 3 failed.
  int WebState() const;
  /// The URL of the last `WebConnect`, cleaned (`NormalizeWebUrl`).
  std::string WebUrl() const;
  /// "Connecting to …", "3 layers", or the error.
  std::string WebStatus() const;
  /// The service's layers once connected. Out-of-range rows read as empty.
  int WebLayerCount() const;
  std::string WebLayerTitle(int row) const;
  std::string WebLayerId(int row) const;
  /// "Point", "Area"…; "" when the service does not say.
  std::string WebLayerGeometry(int row) const;
  std::string WebLayerDescription(int row) const;
  bool WebLayerChosen(int row) const;
  void SetWebLayerChosen(int row, bool chosen);
  /// Opens the ticked layers as overlays and remembers the URL. The error
  /// message, or "".
  std::string AddWebLayers();
  /// The remembered service URLs, most recent first.
  int WebRecentCount() const;
  std::string WebRecentUrl(int i) const;

  // MARK: Layers panel

  /// True once after the core asked to show the layers panel (Overlay ▸ Layers…).
  bool TakeLayersRequest();
  /// True once after the core asked to hide the layers panel (the toolbar toggle).
  bool TakeLayersHideRequest();
  /// The shell reports whether the layers panel is showing (`Desk::SetLayersShown`).
  void SetLayersShown(bool shown);
  /// Rows top of the stack first, as of the last `Tick` or layer change
  /// (`Desk::layers()`). Out-of-range rows read as empty.
  int LayerCount() const;
  std::string LayerName(int row) const;
  std::string LayerTypeName(int row) const;
  std::string LayerIcon(int row) const;
  bool LayerVisible(int row) const;
  bool LayerHasOpacity(int row) const;  ///< false: show no opacity control
  int LayerOpacity(int row) const;      ///< 0..100
  bool LayerCurrent(int row) const;
  bool LayerDirty(int row) const;
  /// Each returns the error message, or "", and repaints.
  std::string SetLayerVisible(int row, bool visible);
  std::string SetLayerOpacity(int row, int percent);
  std::string MoveLayer(int from, int to);
  std::string SelectLayer(int row);

  // MARK: Layer manager (Sources view)

  /// Sources topmost first, as of the same snapshot as the layer rows
  /// (`Desk::sources()`). Out-of-range sources read as empty.
  int SourceCount() const;
  std::string SourceName(int source) const;
  std::string SourcePath(int source) const;  ///< "" for an overlay without a file
  std::string SourceTypeName(int source) const;
  std::string SourceIcon(int source) const;
  /// How many layers are shown: 0 none, 1 some, 2 all.
  int SourceShown(int source) const;
  bool SourceCurrent(int source) const;
  bool SourceDirty(int source) const;
  int SourceLayerCount(int source) const;
  /// The `i`th layer of the source (top first) as a layer row for `LayerName`
  /// and its siblings; -1 out of range.
  int SourceLayerRow(int source, int i) const;
  /// Each returns an error message, "" on success.
  std::string SetSourceVisible(int source, bool visible);
  std::string MoveSource(int from, int to);
  std::string SelectSource(int source);
  /// The right-click menus (`Desk::LayerMenu`, `Desk::SourceMenu`), flattened
  /// at depth 0. They act on the current layer and its source, so the shell
  /// selects the row first, then runs the chosen item through `Execute`.
  int LayerMenuEntryCount() const;
  HostMenuEntry LayerMenuEntryAt(int index) const;
  int SourceMenuEntryCount() const;
  HostMenuEntry SourceMenuEntryAt(int index) const;

  // MARK: Style rules

  /// Layer row `row`'s style rules, top-drawn first, from the same snapshot
  /// as the layer rows. Out-of-range rules read as empty.
  int RuleCount(int row) const;
  std::string RuleName(int row, int rule) const;
  std::string RuleType(int row, int rule) const;  ///< "fill", "line", "circle", "symbol"
  bool RuleShown(int row, int rule) const;
  std::string RuleFilter(int row, int rule) const;  ///< the filter expression; "" for none
  std::string RuleLegend(int row, int rule) const;  ///< "" shows the name
  /// The current rule, as a rule of the current layer's row; -1 for none.
  int CurrentRule() const;
  /// The types a rule can be made with or changed to.
  int RuleTypeCount() const;
  std::string RuleTypeName(int i) const;
  /// Each returns the error message, or "", and repaints. Every edit is undoable.
  std::string SelectRule(int row, int rule);
  std::string AddRule(int row, const std::string& name, const std::string& type);
  std::string DuplicateRule(int row, int rule);
  std::string RenameRule(int row, int rule, const std::string& name);
  std::string SetRuleType(int row, int rule, const std::string& type);
  std::string SetRuleShown(int row, int rule, bool shown);
  std::string MoveRule(int row, int from, int to);
  std::string DeleteRule(int row, int rule);
  // MARK: Sublayers

  /// Layer row `row`'s sublayer tree (`LayerRow::sublayers`), flattened
  /// depth-first: a row's children follow it at one more depth. Out-of-range
  /// rows read as empty.
  int SublayerCount(int row) const;
  std::string SublayerLabel(int row, int sub) const;
  std::string SublayerDetail(int row, int sub) const;
  int SublayerDepth(int row, int sub) const;
  /// 0 hidden, 1 mixed, 2 shown.
  int SublayerShown(int row, int sub) const;
  bool SublayerHasChildren(int row, int sub) const;
  /// Shows or hides the sublayer and everything under it; the error message or "".
  std::string SetSublayerShown(int row, int sub, bool shown);

  /// The rule right-click menu (`Desk::RuleMenu`); it acts on the current
  /// rule, so the shell selects the rule first.
  int RuleMenuEntryCount() const;
  HostMenuEntry RuleMenuEntryAt(int index) const;
  /// True once after the rule menu asked for Add Rule…, Rename or Change Type….
  /// The shell then calls `AddRule`, `RenameRule` or `SetRuleType` on the current rule.
  bool TakeAddRuleRequest();
  bool TakeRuleRenameRequest();
  bool TakeRuleTypeRequest();
  /// True once after Edit Filter… opened the rule filter builder, `kQueryRule`.
  bool TakeRuleFilterRequest();
  std::string RuleFilterTitle() const;
  std::string ApplyRuleFilter();
  void CloseRuleFilter();

  // MARK: Rule style pages

  /// True once after Edit Style… on a rule opened its style pages.
  bool TakeRuleStyleRequest();
  bool RuleStyleOpen() const;
  std::string RuleStyleTitle() const;
  std::string RuleStyleType() const;  ///< the rule's type, which decides the properties
  bool RuleStyleDirty() const;
  /// The rule's properties in page order; `k` below indexes this list.
  int RuleStylePropertyCount() const;
  std::string RuleStylePropertyKey(int k) const;
  std::string RuleStylePropertyPage(int k) const;
  std::string RuleStylePropertyTitle(int k) const;
  /// A `fv::desk::RulePropertyKind`: 0 colour, 1 number, 2 choice, 3 sprite name, 4 field, 5 dash, 6 offset "x y".
  int RuleStylePropertyKind(int k) const;
  double RuleStylePropertyMin(int k) const;
  double RuleStylePropertyMax(int k) const;
  int RuleStylePropertyChoiceCount(int k) const;
  std::string RuleStylePropertyChoice(int k, int i) const;
  /// True when property `k`'s choices are builtin icons, shown as `CopyRuleIcon` previews.
  bool RuleStylePropertyIcons(int k) const;
  /// The builtin icons, sorted by name; the same list an icon property's choices hold.
  int RuleIconCount() const;
  std::string RuleIconName(int i) const;
  /// Copies icon `name` fitted to a `size` x `size` square, premultiplied
  /// RGBA8 on transparent, rows of `size * 4` bytes; a single-colour icon is
  /// drawn in `rgba` (0xRRGGBBAA). False for an unknown name or when it does not fit.
  bool CopyRuleIcon(const std::string& name, int size, uint32_t rgba, uint8_t* out, size_t capacity) const;
  /// The modes property `k` offers, each a `fv::desk::RuleValueMode`: 0 default,
  /// 1 constant, 2 by field value, 3 by numeric class, 4 by zoom, 5 expression.
  int RuleStyleModeCount(int k) const;
  int RuleStyleModeAt(int k, int i) const;
  int RuleStyleMode(int k) const;
  /// The constant; the other value of a field table; the base of a class table.
  std::string RuleStyleConstant(int k) const;
  std::string RuleStyleField(int k) const;
  std::string RuleStyleExpression(int k) const;
  /// Rows of a field, class or zoom table: the key (field value, lower bound, zoom) and the constant.
  int RuleStyleStopCount(int k) const;
  std::string RuleStyleStopKey(int k, int i) const;
  std::string RuleStyleStopValue(int k, int i) const;
  /// Each setter returns the error message, or "", and leaves the value unchanged on error.
  std::string SetRuleStyleMode(int k, int mode);
  std::string SetRuleStyleConstant(int k, const std::string& value);
  std::string SetRuleStyleField(int k, const std::string& field);
  std::string SetRuleStyleStop(int k, int i, const std::string& key, const std::string& value);
  /// Appends a row copying the last one (a zoom table's next level, a field's "value N").
  std::string AddRuleStyleStop(int k);
  std::string RemoveRuleStyleStop(int k, int i);
  /// Fills a field table with the field's distinct values.
  std::string FillRuleStyleValues(int k);
  std::string SetRuleStyleExpression(int k, const std::string& json);
  /// The engine's complaint about `json` as property `k`'s value; "" when it evaluates.
  std::string VerifyRuleStyleExpression(int k, const std::string& json) const;
  /// Fields a value can vary by; `numeric` keeps the integer and real ones (class tables).
  int RuleStyleFieldCount(bool numeric) const;
  std::string RuleStyleFieldName(bool numeric, int i) const;
  std::string RuleStyleLegend() const;
  void SetRuleStyleLegend(const std::string& legend);
  double RuleStyleMinZoom() const;
  double RuleStyleMaxZoom() const;
  std::string SetRuleStyleZoomRange(double min_zoom, double max_zoom);
  /// Writes the draft to the rule as one undoable edit and repaints; the pages stay open.
  std::string ApplyRuleStyle();
  std::string RevertRuleStyle();
  void CloseRuleStyle();
  /// A CSS colour as 0xRRGGBBAA; `fallback` when it does not parse.
  static uint32_t RuleColorRGBA(const std::string& css, uint32_t fallback);
  /// 0xRRGGBBAA as "#rrggbb", or "rgba(r, g, b, a)" when not opaque.
  static std::string RuleColorText(uint32_t rgba);

  // MARK: Properties sheet

  /// True once after the core asked to show the Properties sheet.
  bool TakeLayerPropertiesRequest();
  std::string LayerPropertiesTitle() const;
  /// Rows in order; a row whose section differs from the one before starts a new section.
  int LayerPropertyCount() const;
  std::string LayerPropertySection(int i) const;
  std::string LayerPropertyKey(int i) const;
  std::string LayerPropertyValue(int i) const;
  /// Declares that the shell's Properties dialog shows a layer's General,
  /// Symbology, Labels and Fields tabs (`DeskShell::HostsPropertiesTabs`);
  /// Layer Style… and Layer Fields… then open Properties at their tab. Off
  /// until called.
  void SetPropertiesTabs(bool tabbed);
  /// The tabs Properties shows, in order, each a `fv::desk::PropertiesTab`:
  /// 0 Source (the rows above), 1 General, 2 Symbology, 3 Labels, 4 Fields.
  /// The style tabs read the layer style accessors, the Fields tab the layer
  /// fields accessors. Out of range reads as -1 and "".
  int LayerPropertiesTabCount() const;
  int LayerPropertiesTabAt(int i) const;
  std::string LayerPropertiesTabTitle(int i) const;
  /// The tab to open at, a `fv::desk::PropertiesTab`.
  int LayerPropertiesTab() const;
  bool LayerPropertiesDirty() const;
  /// Applies every tab with changes and repaints; ask about
  /// `LayerFieldsLoss()` first. Returns the error message, or "".
  std::string ApplyLayerProperties();
  std::string RevertLayerProperties();
  /// The dialog closed; its tabs' unapplied changes are dropped.
  void CloseLayerProperties();
  /// The General tab: false for a source or a shell without tabs.
  bool LayerGeneralOpen() const;
  std::string LayerGeneralName() const;
  std::string LayerGeneralDescription() const;
  std::string LayerGeneralCredits() const;
  /// The scale range as "1:50,000"; "" for no limit. The minimum is the scale
  /// zoomed furthest out at which the layer still draws, the maximum the
  /// scale zoomed furthest in.
  std::string LayerGeneralMinScale() const;
  std::string LayerGeneralMaxScale() const;
  /// Replaces the General draft, the scales as typed ("1:50,000", "50000",
  /// "" for no limit). Returns the error message, or "".
  std::string SetLayerGeneral(const std::string& name, const std::string& description, const std::string& credits,
                              const std::string& min_scale, const std::string& max_scale);
  /// The Display tab: opacity (when `LayerDisplayHasOpacity`) and, for a
  /// feature layer, the map tip and hyperlink fields ("" for none) chosen
  /// from `LayerDisplayField*`.
  bool LayerDisplayOpen() const;
  bool LayerDisplayHasOpacity() const;
  int LayerDisplayOpacity() const;
  int LayerDisplayFieldCount() const;
  std::string LayerDisplayFieldName(int i) const;
  std::string LayerDisplayFieldTitle(int i) const;
  std::string LayerDisplayMapTipField() const;
  std::string LayerDisplayHyperlinkField() const;
  /// Replaces the Display draft. Returns the error message, or "".
  std::string SetLayerDisplay(int opacity, const std::string& map_tip_field, const std::string& hyperlink_field);
  /// The Selection tab: the default halo, or a colour (0xRRGGBBAA) and width
  /// in pixels of the layer's own.
  bool LayerSelectionOpen() const;
  bool LayerSelectionUsesDefault() const;
  uint32_t LayerSelectionColor() const;
  double LayerSelectionWidth() const;
  /// Features selected in the layer now.
  int LayerSelectionCount() const;
  std::string SetLayerSelection(bool use_default, uint32_t rgba, double width_px);

  // MARK: Query builder

  /// The query builders: 0 is the Definition Query tab of Properties, 1 is
  /// Select by Attributes, 2 a style rule's filter. Every accessor below takes one as `which`.
  static constexpr int kQueryDefinition = 0;
  static constexpr int kQuerySelect = 1;
  static constexpr int kQueryRule = 2;  ///< a style rule's filter
  bool QueryOpen(int which) const;
  /// The fields a clause can test.
  int QueryFieldCount(int which) const;
  std::string QueryFieldName(int which, int i) const;
  std::string QueryFieldTitle(int which, int i) const;
  /// The comparisons, each a `fv::desk::QueryOp`.
  int QueryOpCount() const;
  std::string QueryOpTitle(int op) const;
  bool QueryOpTakesValue(int op) const;
  /// False: every clause must hold ("and"); true: any clause ("or").
  bool QueryMatchAny(int which) const;
  void SetQueryMatchAny(int which, bool any);
  int QueryClauseCount(int which) const;
  std::string QueryClauseField(int which, int i) const;
  int QueryClauseOp(int which, int i) const;
  std::string QueryClauseValue(int which, int i) const;
  /// The new clause's index; -1 when no builder is open.
  int AddQueryClause(int which);
  /// Each returns the error message, or "".
  std::string RemoveQueryClause(int which, int i);
  std::string SetQueryClause(int which, int i, const std::string& field, int op, const std::string& value);
  /// True while the query is an expression typed by hand rather than clauses.
  bool QueryIsCustom(int which) const;
  /// The query as a filter expression (JSON); "" for none or when a clause is
  /// incomplete (`QueryExpressionError` says why).
  std::string QueryExpression(int which) const;
  std::string QueryExpressionError(int which) const;
  /// Replaces the query with an expression typed by hand; clauses when it has
  /// the builder's shape. Returns the error message, or "".
  std::string SetQueryExpression(int which, const std::string& json);
  /// The query as a sentence: `depth > 7 and name contains “ash”`.
  std::string QueryText(int which) const;
  /// "2 of 3 features match", or the error.
  std::string VerifyQuery(int which) const;
  /// Up to 200 distinct values of `field`, sorted, one per line.
  std::string QuerySampleValues(int which, const std::string& field) const;

  // MARK: Select by Attributes

  /// True once after the core asked to show Select by Attributes.
  bool TakeSelectByAttributesRequest();
  /// "Select by Attributes — <layer>"; "" when it is not open.
  std::string SelectByAttributesTitle() const;
  /// The ways to combine with the selection, each a `fv::desk::SelectionMethod`.
  int SelectionMethodCount() const;
  std::string SelectionMethodTitle(int method) const;
  /// Selects the matching features and repaints; the dialog stays open.
  /// Returns the error message, or "".
  std::string ApplySelectByAttributes(int method);
  /// Features selected in the dialog's layer now.
  int SelectByAttributesSelectedCount() const;
  void CloseSelectByAttributes();

  // MARK: Feature form

  /// True once after the core asked to show the feature form (Edit Feature…,
  /// Edit Point…, a table row).
  bool TakeFeatureFormRequest();
  bool FeatureFormOpen() const;
  std::string FeatureFormTitle() const;
  /// True when the open form is over a read-only layer: show values, offer no Apply.
  bool FeatureFormViewOnly() const;
  /// Controls in form order. Out-of-range indexes read as empty.
  int FormFieldCount() const;
  /// A `fv::desk::FormControl` value: 0 text, 1 multi-line, 2 integer,
  /// 3 number, 4 check box, 5 date, 6 date and time, 7 date range, 8 choice,
  /// 9 phone, 10 URL, 11 email, 12 read-only.
  int FormFieldControl(int i) const;
  std::string FormFieldTitle(int i) const;
  std::string FormFieldDescription(int i) const;
  std::string FormFieldUnit(int i) const;
  bool FormFieldRequired(int i) const;
  int FormFieldChoiceCount(int i) const;
  std::string FormFieldChoice(int i, int choice) const;
  std::string FormFieldText(int i) const;
  std::string FormFieldEndText(int i) const;  ///< a date range's end
  /// The last `ValidateFeatureForm` or apply's complaint about this control; "".
  std::string FormFieldError(int i) const;
  /// tel:, mailto: or a web URL for the control's text; "" when it has no action.
  std::string FormFieldActionUrl(int i) const;
  /// Each returns the error message, or "".
  std::string SetFormFieldText(int i, const std::string& text);
  std::string SetFormFieldEndText(int i, const std::string& text);
  bool FeatureFormDirty() const;
  std::string ValidateFeatureForm();
  /// Writes the form to the layer and repaints; the form stays open.
  std::string ApplyFeatureForm();
  std::string RevertFeatureForm();
  void CloseFeatureForm();

  // MARK: Attribute table

  /// True once after the core asked to show the attribute table.
  bool TakeAttributeTableRequest();
  bool AttributeTableOpen() const;
  std::string AttributeTableTitle() const;
  int TableColumnCount() const;
  std::string TableColumnTitle(int column) const;
  bool TableColumnNumeric(int column) const;  ///< align right
  int TableRowCount() const;
  std::string TableCell(int row, int column) const;
  /// `column` -1 sorts by feature id.
  void SortTable(int column, bool ascending);
  int TableSortColumn() const;
  bool TableSortAscending() const;
  void SetTableFilter(const std::string& text);
  /// Re-reads the layer, for edits made outside the form (drags, undo).
  std::string ReloadAttributeTable();
  /// Selects the row's feature on the map. Returns the error message, or "".
  std::string SelectTableRow(int row);
  /// The row of the selected feature; -1 for none.
  int SelectedTableRow() const;
  /// Opens the feature form on the row's feature.
  std::string EditTableRow(int row);
  void CloseAttributeTable();

  // MARK: Layer style

  /// True once after the core asked to show the style dialog (Layer Style…,
  /// Style This Feature…).
  bool TakeLayerStyleRequest();
  bool LayerStyleOpen() const;
  std::string LayerStyleTitle() const;
  /// True when the dialog styles one feature: one entry, no renderer controls.
  bool LayerStyleIsFeature() const;
  bool LayerStyleDirty() const;
  /// 0 single, 1 categorised, 2 graduated, 3 rules.
  int StyleRenderer() const;
  /// Each setter returns the error message, or "". From rules to 0–2 is
  /// Regenerate…, which replaces the rules; to 3 turns the style into rules.
  std::string SetStyleRenderer(int renderer);
  /// A categorised style as one rule per value (`LayerStyleModel::CategoriseIntoRules`).
  std::string CategoriseStyleIntoRules();
  /// The fields the current renderer can classify by.
  int StyleFieldCount() const;
  std::string StyleFieldName(int i) const;
  std::string StyleFieldTitle(int i) const;
  std::string StyleField() const;
  std::string SetStyleField(const std::string& name);
  /// Graduated options: class count, mode (0 equal interval, 1 quantile),
  /// vary (0 colour ramp, 1 size).
  int StyleClassCount() const;
  int StyleClassMode() const;
  int StyleClassVary() const;
  /// Sets the graduated options (ignored for categorised) and reclassifies.
  std::string ClassifyStyle(int classes, int mode, int vary);
  /// Legend rows: the classes, then "Other"; the one symbol; or under rules
  /// one row per legend title (`RuleLegend`), whose label sets that title.
  int StyleEntryCount() const;
  bool StyleEntryIsOther(int i) const;
  std::string StyleEntryLabel(int i) const;
  /// A category value or class lower bound; "" for other rows.
  std::string StyleEntryValue(int i) const;
  std::string SetStyleEntryLabel(int i, const std::string& label);
  std::string SetStyleEntryValue(int i, const std::string& value);
  std::string AddStyleEntry();
  std::string RemoveStyleEntry(int i);
  /// Copies entry `i`'s swatch, RGBA8 on opaque white, rows of `width * 4`
  /// bytes, into `out`. False when nothing is open or it does not fit.
  bool CopyStyleSwatch(int i, int width, int height, double scale, uint8_t* out, size_t capacity) const;
  /// The symbol properties the layer's geometry shows, in dialog order;
  /// `k` below indexes this list.
  int StylePropertyCount() const;
  /// 0 colour, 1 number (pixels), 2 choice.
  int StylePropertyKind(int k) const;
  std::string StylePropertyTitle(int k) const;
  /// "Point", "Line" or "Area".
  std::string StylePropertyGroup(int k) const;
  int StylePropertyChoiceCount(int k) const;
  std::string StylePropertyChoice(int k, int choice) const;
  /// Entry `i`'s property `k`; a colour is 0xRRGGBBAA.
  uint32_t StyleColor(int i, int k) const;
  double StyleNumber(int i, int k) const;
  int StyleChoice(int i, int k) const;
  std::string SetStyleColor(int i, int k, uint32_t rgba);
  std::string SetStyleNumber(int i, int k, double value);
  std::string SetStyleChoice(int i, int k, int choice);
  /// Whether the styled feature has its own symbol; false for a layer style.
  bool StyleHasOverride() const;
  std::string ClearStyleOverride();
  /// Fields a label can show (any but blobs).
  int StyleLabelFieldCount() const;
  std::string StyleLabelFieldName(int i) const;
  std::string StyleLabelFieldTitle(int i) const;
  /// "" = no labels.
  std::string StyleLabelField() const;
  double StyleLabelSize() const;
  std::string SetStyleLabel(const std::string& field, double size_px);
  /// Writes the draft to the overlay and repaints; the dialog stays open.
  std::string ApplyLayerStyle();
  std::string RevertLayerStyle();
  void CloseLayerStyle();

  // MARK: Layer fields

  /// True once after the core asked to show the Layer Fields dialog.
  bool TakeLayerFieldsRequest();
  bool LayerFieldsOpen() const;
  std::string LayerFieldsTitle() const;
  bool LayerFieldsDirty() const;
  /// The storage types and roles the editor's pop-ups offer.
  int FieldTypeCount() const;
  std::string FieldTypeTitle(int k) const;
  int FieldRoleCount() const;
  std::string FieldRoleTitle(int k) const;
  int LayerFieldCount() const;
  std::string LayerFieldName(int i) const;
  /// The field's name when the dialog opened; "" for a new field.
  std::string LayerFieldOriginalName(int i) const;
  /// Indexes into the type and role pop-ups; -1 for a type the editor does
  /// not offer (binary).
  int LayerFieldType(int i) const;
  int LayerFieldRole(int i) const;
  std::string LayerFieldTitle(int i) const;
  std::string LayerFieldDescription(int i) const;
  std::string LayerFieldUnit(int i) const;
  bool LayerFieldRequired(int i) const;
  /// The default, minimum and maximum as typed text; "" for none.
  std::string LayerFieldDefault(int i) const;
  std::string LayerFieldMin(int i) const;
  std::string LayerFieldMax(int i) const;
  /// One choice per line, "value" or "value = Label".
  std::string LayerFieldChoices(int i) const;
  /// The index of the new field.
  int AddLayerField();
  /// Each setter returns the error message, or "".
  std::string RemoveLayerField(int i);
  std::string MoveLayerField(int from, int to);
  /// Replaces every property of field `i` at once, from the editor's controls.
  std::string SetLayerField(int i, const std::string& name, int type, int role, const std::string& title,
                            const std::string& description, const std::string& unit, bool required,
                            const std::string& default_text, const std::string& min_text,
                            const std::string& max_text, const std::string& choices);
  /// What applying would lose or break in the layer's style, as sentences;
  /// "" when nothing. Ask before `ApplyLayerFields` when it is not empty.
  std::string LayerFieldsLoss() const;
  std::string ApplyLayerFields();
  std::string RevertLayerFields();
  void CloseLayerFields();

  // MARK: New layer

  /// True once after the core asked to show the New Layer dialog.
  bool TakeNewLayerRequest();
  bool NewLayerOpen() const;
  int NewLayerTemplateCount() const;
  std::string NewLayerTemplateTitle(int i) const;
  int NewLayerTemplate() const;
  std::string SetNewLayerTemplate(int i);
  int NewLayerGeometryCount() const;
  std::string NewLayerGeometryTitle(int k) const;
  int NewLayerGeometry() const;
  std::string SetNewLayerGeometry(int k);
  std::string NewLayerName() const;
  void SetNewLayerName(const std::string& name);
  /// 0 a new file, 1 a table added to an existing GeoPackage, 2 not saved yet.
  int NewLayerTarget() const;
  std::string SetNewLayerTarget(int target);
  /// 0 GeoPackage, 1 GeoJSON.
  int NewLayerFormat() const;
  std::string SetNewLayerFormat(int format);
  std::string NewLayerPath() const;
  void SetNewLayerPath(const std::string& path);
  /// The template's fields, one "Title — Type" per line.
  std::string NewLayerFieldSummary() const;
  /// Writes the layer and opens it; the dialog closes on success.
  std::string CreateNewLayer();
  void CloseNewLayer();

  // MARK: Route elevation profile

  /// True once after the core asked to show the route profile window.
  bool TakeRouteProfileRequest();
  bool RouteProfileOpen() const;
  /// The window closed; the core stops re-sampling.
  void CloseRouteProfile();
  std::string RouteProfileTitle() const;
  /// The summary line: distance, min, max, gain, loss, sample count.
  std::string RouteProfileStats() const;
  /// Lays the chart out for a window of that size, in points; the accessors
  /// below read that layout. Call again after `profile_changed` or a resize.
  void LayoutRouteProfile(double width_pt, double height_pt);
  HostChartBox RouteProfileBox() const;
  /// Shown instead of the plot when there is nothing to draw.
  std::string RouteProfileMessage() const;
  /// Axis 0 is distance (x positions), 1 is elevation (y positions).
  int RouteProfileTickCount(int axis) const;
  double RouteProfileTickPos(int axis, int index) const;
  std::string RouteProfileTickLabel(int axis, int index) const;
  /// The terrain in runs of known ground; a gap in the data ends a run.
  int RouteProfileRunCount() const;
  int RouteProfileRunLength(int run) const;
  double RouteProfileRunX(int run, int index) const;
  double RouteProfileRunY(int run, int index) const;
  /// x of each interior waypoint.
  int RouteProfileVertexCount() const;
  double RouteProfileVertexX(int index) const;
  /// Distance, elevation and position of the sample nearest `x_pt` in the
  /// last layout; "" outside the plot.
  std::string RouteProfileReadout(double x_pt) const;

  // MARK: Route key

  /// Refreshes the route key from the current route and returns its
  /// generation, which changes whenever anything below does.
  uint64_t RouteKeyGeneration();
  /// True once after the core asked to show the Route Key window (the route
  /// editor's Route Key tool or the `route.key` command).
  bool TakeRouteKeyRequest();
  /// True once after the core asked to hide it (the same toggle).
  bool TakeRouteKeyHideRequest();
  /// The shell reports whether the Route Key window is showing, which the
  /// toggle's checked state follows.
  void SetRouteKeyShown(bool shown);
  /// False: no route; the window shows an empty key.
  bool RouteKeyHasRoute() const;
  /// The profile the key prices with, e.g. "bicycle".
  std::string RouteKeyProfile() const;
  int RouteKeyGroupCount() const;
  std::string RouteKeyGroupTitle(int group) const;
  std::string RouteKeyGroupSubtitle(int group) const;
  int RouteKeyRowCount(int group) const;
  std::string RouteKeyRowLabel(int group, int row) const;
  std::string RouteKeyRowDetail(int group, int row) const;
  /// What the profile makes of the way, e.g. "Bike Kiawah prefers ...".
  std::string RouteKeyRowSentence(int group, int row) const;
  /// The row's tier word; "" when not costed.
  std::string RouteKeyRowTier(int group, int row) const;
  /// The slider's stop words, best first; 0 for a row without a slider.
  int RouteKeyRowStopCount(int group, int row) const;
  std::string RouteKeyRowStopWord(int group, int row, int stop) const;
  /// The slider's position and the shipped profile's; -1 without a slider.
  int RouteKeyRowStop(int group, int row) const;
  int RouteKeyRowDefaultStop(int group, int row) const;
  /// The slider is off its default.
  bool RouteKeyRowAdjusted(int group, int row) const;
  bool RouteKeyRowLocked(int group, int row) const;
  std::string RouteKeyRowLockReason(int group, int row) const;
  /// The route's path-type halo colour for the row, 0xRRGGBBAA; false and
  /// 0 when the profile excludes the way.
  bool RouteKeyRowHasSwatch(int group, int row) const;
  uint32_t RouteKeyRowSwatch(int group, int row) const;
  /// Moves a row's slider and replans the routes on the key's profile;
  /// returns "" or why not (a locked row, a row without a slider).
  std::string SetRouteKeyStop(int group, int row, int stop);
  /// The key's profile has slider positions to reset.
  bool RouteKeyAdjusted() const;
  /// Reset all: clears the key's profile's positions and replans; "" or why not.
  std::string ResetRouteKey();
  /// The route's colour-by: 0 Plain, 1 Slope, 2 Path type.
  int RouteKeyColoring() const;
  /// Sets the route's `route_coloring`; "" or why not.
  std::string SetRouteKeyColoring(int coloring);
  /// Slope can be chosen; otherwise `RouteKeySlopeReason` says why.
  bool RouteKeySlopeEnabled() const;
  std::string RouteKeySlopeReason() const;
  /// The slope colours a route is drawn with, as legend stops from steep
  /// descent to steep climb: the grade in percent (positive is uphill) and
  /// the colour, 0xRRGGBBAA. Level ground (alpha 0) keeps the route's colour.
  int RouteKeySlopeStopCount() const;
  double RouteKeySlopeStopGrade(int stop) const;
  uint32_t RouteKeySlopeStopColor(int stop) const;

  // MARK: Settings

  /// Loads peregrine.ini (`fv::Settings::LoadDefault`) and the user settings
  /// file at `user_settings_path` ("" for `DefaultUserSettingsPath()`), lays
  /// the user settings over it, and applies the map options. Applied options
  /// are saved to that file, unless it exists and would not read. Returns the
  /// first error message, or "".
  std::string LoadSettings(const std::string& user_settings_path);
  /// The data shipped with the app (`SetAppDataDir`): the datum tables, the
  /// default OSM style and the base map are found there. Call before LoadSettings.
  void SetAppDataDir(const std::string& dir);

  // MARK: Shell state

  /// Interface state both shells keep in the user settings file as
  /// `shell.<key>`, so the mac and Linux apps share keys and file. Keys in use:
  /// `last_catalog` (written by OpenCatalog), `last_view` ("lat,lon,scale",
  /// RememberView), `find.map_view_only` and `layers_panel.shown` ("1"/"0").
  /// Changes are written on the next Tick or by SaveUserSettings.
  std::string ShellState(const std::string& key) const;
  void SetShellState(const std::string& key, const std::string& value);
  /// `ShellState(key)` read as "1"/"0"; `def` when the key is absent.
  bool ShellFlag(const std::string& key, bool def) const;
  void SetShellFlag(const std::string& key, bool value);
  /// The catalog last opened successfully, or "".
  std::string LastCatalog() const;
  /// Stores the camera as `last_view`.
  void RememberView();
  /// Moves to the camera stored by RememberView; false when there is none.
  bool RestoreView();
  /// Writes the user settings file now if anything changed (as at quit).
  /// Returns the error message, or "".
  std::string SaveUserSettings();

  // MARK: Application log

  /// Starts the log file in `directory` ("" for the platform's log directory)
  /// at the `log.level` setting, and writes a first line with `app_version`,
  /// the OS, the settings files and the catalog. Call after LoadSettings; a
  /// second call does nothing. Returns the error message, or "".
  std::string StartLog(const std::string& directory, const std::string& app_version);
  /// The file the log is writing now, or "" before StartLog.
  std::string LogFilePath() const;

  // MARK: Overlay Manager (port/extensions-plan.md §5)

  /// Scans the package directories and loads every enabled package; call
  /// once at launch. `user_dir` "" uses the per-user default. Enables the
  /// Tools ▸ Overlay Manager command.
  void LoadPackages(const std::string& system_dir, const std::string& user_dir,
                    const std::string& host_version);
  /// Applies the user's tools.json (`Desk::LoadToolConfig`) at `path`, ""
  /// for `DefaultToolConfigPath()`. Call after `LoadPackages`. Returns the
  /// error message, or "".
  std::string LoadToolConfig(const std::string& path);
  /// True once after the core asked to show the Overlay Manager.
  bool TakeOverlayManagerRequest();
  /// Every package found, the winning copy of an id first, in scan order.
  int PackageCount() const;
  HostPackage PackageAt(int index) const;
  /// True while an install, disable or removal waits for the next launch.
  bool PackagesRestartPending() const;
  /// Reads a .pgpkg or package directory for the install confirmation;
  /// `error` is set when it is not an installable package.
  HostPackage InspectPackage(const std::string& path) const;
  /// Installs a .pgpkg (copied into the user directory).
  HostInstallOutcome InstallPackage(const std::string& path);
  /// Uses a package directory in place.
  HostInstallOutcome LinkPackage(const std::string& dir);
  /// Each returns the error message, or "".
  std::string SetPackageEnabled(const std::string& id, bool enabled);
  std::string RemovePackage(const std::string& id);

  // MARK: Pack builder (port/pack-builder-plan.md)

  /// Enables Tools ▸ Build Pippin Pack…. `defaults_dir` holds pippin.ini,
  /// pippin-ini.schema.json, bike-weights-city.json, config-peregrine.json and
  /// process-peregrine.lua (tilemaker), fonts/DejaVuSans.ttf with
  /// fonts/LICENSE_DEJAVU and an optional maki/ palette; "" is `pack-builder/`
  /// under the app data dir. The default map styles are
  /// osm-styles/osm-bike-style.json and osm-bike-style-dark.json beside it.
  void EnablePackBuilder(const std::string& defaults_dir);
  /// True once after the core asked to show the pack builder.
  bool TakePackBuilderRequest();
  std::string PackField(int field) const;
  /// What an empty style or rules field uses, for its placeholder:
  /// "Peregrine default (osm-bike-style.json)". "" for other fields.
  std::string PackFieldDefault(int field) const;
  /// Returns the error message, or "". A road source replaces the job's list.
  /// Naming tiles or roads by hand switches the job to manual sources.
  std::string SetPackField(int field, const std::string& value);
  bool PackBeach() const;
  void SetPackBeach(bool beach);
  /// Tides from NOAA (PB-D23): the build fetches the table from the station
  /// below; off, the Tide table file row (`kPackTides`) is used and kept.
  bool PackTidesNoaa() const;
  void SetPackTidesNoaa(bool on);
  /// The job's NOAA station id, as the editable field shows it; "" means the
  /// nearest station to the area's centre.
  std::string PackTideStation() const;
  void SetPackTideStation(const std::string& id);
  /// The station the build will use once found: its NOAA id and name; "" before.
  std::string PackTideStationId() const;
  std::string PackTideStationName() const;
  /// The station line: name, id and distance, "Finding the NOAA tide
  /// station…", or why there is none. "" with NOAA tides off or no area.
  std::string PackTideStationText() const;
  bool PackBoundsValid() const;
  /// 0 west, 1 south, 2 east, 3 north, in degrees.
  double PackBound(int side) const;
  /// Returns the error message, or "". An inverted box is put in order.
  std::string SetPackBounds(double west, double south, double east, double north);
  /// Feature overlays (PB-D25): the open overlays over the area, top of the
  /// stack first, then job entries whose overlay is not open. None without an area.
  int PackOverlayCount() const;
  HostPackOverlay PackOverlayAt(int row) const;
  /// Gives a row a `HostPackRole`; false, with no change, for a role the row
  /// does not allow or a second Points.
  bool SetPackOverlayRole(int row, int role);
  /// The read-only map styles line: the light and dark OSM styles in use,
  /// "Peregrine default (<file>)" for the shipped ones.
  std::string PackStylesText() const;
  /// The read-only route weights line: "Route weights: as shipped", or the
  /// profiles the route key's adjustments change in the pack's rules.
  std::string PackRulesAdjustmentText() const;
  /// Include elevation in routes: with it on, the build takes every catalogued
  /// DTED and lidar source over the area. Until set it follows the area's coverage.
  bool PackIncludeElevation() const;
  void SetPackIncludeElevation(bool on);
  /// The read-only line under the box: how much of the area the catalog's
  /// elevation covers, or "Draw the area first".
  std::string PackElevationText() const;
  /// The pippin.ini settings pages (`PackBuilderModel::SettingsPages`); 0 without a schema.
  int PackSettingsPageCount() const;
  HostPackPage PackSettingsPageAt(int index) const;
  int PackSettingCount(const std::string& page) const;
  HostPackSetting PackSettingAt(const std::string& page, int index) const;
  /// Sets a setting from its control's text ("true"/"false" for a checkbox, a
  /// choice's value). Returns the error message, or "". "" unsets an optional key.
  std::string SetPackSetting(const std::string& key, const std::string& text);
  /// Returns a setting to the pack's own value.
  void ResetPackSetting(const std::string& key);
  /// What stops a build, one per line; "" when it can be built.
  std::string PackProblems() const;
  /// What the user should know before a build but does not stop it.
  int PackWarningCount() const;
  std::string PackWarningAt(int i) const;
  /// Tiles the cut may copy over the area (`PackBuilderModel::EstimatedTiles`).
  int64_t PackEstimatedTiles() const;
  /// The cost line under the area (`PackBuilderModel::EstimateText`); "" without an area.
  std::string PackEstimateText() const;
  /// True when the tiles source is an .osm.pbf or .osm that tilemaker builds from.
  bool PackTilesFromOsm() const;
  /// True when the job takes its tiles and roads from the user's catalog
  /// (PB-D21); false when it names them by hand (the Tiles and Roads rows).
  bool PackSourcesFromCatalog() const;
  void SetPackSourcesFromCatalog(bool on);
  /// The read-only line shown in place of the Tiles and Roads rows in catalog
  /// mode: "OpenStreetMap: kiawah.osm.pbf — tiles current", or the shortfall.
  /// "" in manual mode or without an area.
  std::string PackSourcesText() const;
  /// True when the chosen extract's tiles are missing or stale and no tile
  /// build is running: the dialog offers Build Tiles.
  bool PackCanBuildTiles() const;
  /// Builds the missing or stale tile sets of the user's catalog
  /// (`BuildOsmTiles`); the job's sources are resolved again as each set
  /// lands. "" when started; else why not.
  std::string BuildPackTiles();
  /// The tilemaker binary and the directory it runs in, kept in the user
  /// settings as `osm_tiles.tilemaker` and `osm_tiles.tilemaker_dir`, which
  /// Map Options > OpenStreetMap edits.
  /// "" uses $FV_TILEMAKER / PATH and $FV_TILEMAKER_DIR / the binary's directory.
  std::string PackTilemaker() const;
  void SetPackTilemaker(const std::string& path);
  std::string PackTilemakerDir() const;
  void SetPackTilemakerDir(const std::string& dir);
  /// Each returns the error message, or "".
  std::string OpenPackJob(const std::string& path);
  std::string SavePackJob(const std::string& path);
  /// The job's file; "" for a new job.
  std::string PackJobPath() const;
  bool PackJobDirty() const;
  /// Enters or leaves editing the pack area on the map. Returns the error message, or "".
  std::string EditPackArea(bool on);
  bool EditingPackArea() const;
  /// Starts building into `out_dir`, and a .pippinpack beside it when `zip`.
  /// Returns the error message, or "".
  std::string StartPackBuild(const std::string& out_dir, bool zip);
  bool PackBuildActive() const;
  double PackBuildFraction() const;
  std::string PackBuildStep() const;
  void CancelPackBuild();
  /// The finished build's lines for the user; "" before the first build.
  std::string PackBuildSummary() const;
  /// True when the last build finished without error.
  bool PackBuildSucceeded() const;
  /// The last successful build's pack directory, for Reveal in Finder.
  std::string PackBuildOutput() const;
  /// Leaves area editing; call when the window closes. A running build continues.
  void ClosePackBuilder();

  // MARK: Pack session

  /// Enables File ▸ Open Pippin Pack….
  void EnablePackSession();
  /// True once after File ▸ Open Pippin Pack… asked the shell to choose a
  /// pack (a folder, pack.json or .pippinpack); open the choice with OpenPack.
  bool TakeOpenPackRequest();
  /// Opens the pack at `path` as a session (`Desk::OpenPack`). Returns the
  /// error message, or "".
  std::string OpenPack(const std::string& path);
  /// Ends the pack session and restores what it replaced.
  void ClosePack();
  /// The open pack's display name; "" without a session.
  std::string PackSessionName() const;
  /// The open pack's layers left out of the session, one per line; "" when none.
  std::string PackSessionProblems() const;
  /// Follows the app's light or dark appearance (the pack's dark style).
  void SetDarkAppearance(bool dark);

  // MARK: Background jobs

  /// True while a catalog build, ENC import or OSM tile build runs.
  bool JobActive() const;
  /// 0…1, by data sources (or OSM tile sets) finished.
  double JobFraction() const;
  /// What the job is doing now, for a progress line.
  std::string JobText() const;
  /// Stops the job after the data source in progress; an OSM tile build
  /// stops at once and drops the set in progress.
  void CancelJob();
  /// Starts building the tiles of every catalogued .osm.pbf whose tiles are
  /// missing or stale; a finished Generate Coverage does this by itself.
  /// "" when started or nothing needed building; else why not.
  std::string BuildOsmTiles();
  /// True while the job is an OSM tile build, which the shell shows without
  /// blocking the window (the catalog scan keeps its modal progress).
  bool JobIsOsmTiles() const;

  // MARK: OSM tile files

  /// The tilemaker Lua profile and config OSM tiles are built with
  /// (`osm_tiles.profile`, `osm_tiles.config`); "" is the shipped default.
  std::string OsmTileProfile() const;
  std::string OsmTileConfig() const;
  /// Set and saved with the user settings; "" restores the default. Map
  /// Options sets them the same way.
  void SetOsmTileProfile(const std::string& path);
  void SetOsmTileConfig(const std::string& path);
  /// True once after either file changed (here or through Map Options): the
  /// shell asks "Regenerate the OpenStreetMap tile sets now?". Later needs no
  /// call; the next coverage scan finds the sets stale and rebuilds them.
  bool TakeOsmTileFilesChange();
  /// Yes: rescans the catalog's OSM sources and rebuilds every set whose
  /// profile, config or pbf changed, in the background (`JobIsOsmTiles`).
  /// "" when started or nothing needed building; else why not.
  std::string RegenerateOsmTiles();

  // MARK: Surface and input (points, top-left origin)

  void Resize(double width_pt, double height_pt, double display_scale,
              double mm_per_point);
  /// Replaces the monotonic clock, in seconds, that times pans and flings.
  /// For tests: a frozen clock makes every drag instantaneous.
  void SetClock(double (*clock)());
  void Hover(double x, double y);
  void HoverExit();
  /// The floating tip for what is under the pointer: an overlay's hit, else
  /// the base map's named feature; empty for none.
  std::string HoverToolTip() const;
  /// While an overlay editor is active the press goes to the overlay stack
  /// first; the drag and release follow it there when an overlay took it,
  /// and pan the map otherwise.
  void PointerDown(double x, double y);
  /// `shift` extends a feature selection (shift-click, shift-drag box).
  void PointerDown(double x, double y, bool shift);
  /// `clicks` is 2 for the second press of a double-click.
  void PointerDown(double x, double y, bool shift, int clicks);
  /// A press that pans the map whatever overlay is being edited (the space
  /// bar held); the drag and release follow it.
  void PanPointerDown(double x, double y);

  // MARK: Map context menu

  /// Builds the map's right-click menu at `x, y` (`Desk::MapContextMenu`), with
  /// the road network and the base map after the overlays in its Get Info
  /// section, and keeps it until the next call; the number of entries, 0 for no menu.
  /// Flattened in preorder like `MenuEntryAt`: a submenu's entries follow it
  /// at `depth + 1`. Entries have no command id; run them by index.
  int OpenMapMenu(double x, double y);
  HostMenuEntry MapMenuEntryAt(int index) const;
  bool MapMenuEntryEnabled(int index) const;
  bool MapMenuEntryChecked(int index) const;
  /// Runs entry `index` of the kept menu and forgets the menu.
  void RunMapMenuEntry(int index);

  // MARK: Get Info

  /// True once after a map menu's Get Info… asked to show the sheet.
  bool TakeItemInfoRequest();
  std::string ItemInfoTitle() const;
  /// Rows in order; a row whose section differs from the one before starts a new section.
  int ItemInfoCount() const;
  std::string ItemInfoSection(int i) const;
  std::string ItemInfoKey(int i) const;
  std::string ItemInfoValue(int i) const;
  void PointerDrag(double x, double y);
  void PointerUp(double x, double y);
  /// A key press for the overlay being edited. `key` is an fv::Key value
  /// (Win32 virtual-key code; letters uppercase), `text` the character
  /// typed or 0. False when nothing used it.
  bool KeyDown(int key, uint32_t text, bool shift, bool ctrl, bool alt, bool meta);
  /// `precise` (trackpad) pans by (dx, dy); a wheel steps the ladder once per
  /// notch of `dy`, positive zooming in.
  void Scroll(double x, double y, double dx, double dy, bool precise);
  void MagnifyBegin(double x, double y);
  /// `factor` > 1 zooms in, relative to the previous event of the pinch.
  void Magnify(double x, double y, double factor);
  void MagnifyEnd(double x, double y);
  /// Turns the chart clockwise by `degrees` about (x, y), relative to the
  /// previous event of a rotate gesture.
  void Rotate(double x, double y, double degrees);
  /// One ladder step about the cursor (Page Up is +1).
  void Step(int direction);

  // MARK: Frames

  /// Requests a frame when the view changed and picks up a finished one.
  HostTick Tick();
  bool HasFrame() const;
  int FrameWidth() const;   ///< pixels
  int FrameHeight() const;  ///< pixels
  /// RGBA8, premultiplied, rows of `FrameWidth() * 4` bytes. Valid until the
  /// next `Tick()`; null when there is no frame.
  const uint8_t* FramePixels() const;
  /// Copies the frame's pixels into `out`, which holds `capacity` bytes.
  /// False when there is no frame or it does not fit. The Swift shell's
  /// accessor: a pointer into a reference type is not imported.
  bool CopyFrame(uint8_t* out, size_t capacity) const;
  /// The display scale the frame was rendered at (pixels per point).
  double FrameDisplayScale() const;
  FramePlacement Placement() const;
  /// Blocks until the render and magnifier workers are idle; for tests and screenshots.
  void WaitForRender();
  /// Frames delivered since creation; an interrupted render is not counted.
  uint64_t FramesRendered() const;

  // MARK: Magnifier (port/magnifier-plan.md)

  bool LensVisible() const;
  void SetLensVisible(bool visible);
  /// The circle's centre and diameter in points; the circle and its collar are
  /// kept inside the window.
  double LensCenterX() const;
  double LensCenterY() const;
  double LensDiameter() const;
  /// The diameter of the lens and its collar, in points; the lens frame is drawn
  /// clipped to a circle this wide.
  double LensOuterDiameter() const;
  /// True when (x, y) is inside the lens; a press there should drag the lens.
  bool LensHit(double x, double y) const;
  /// Moves the lens centre to (x, y), in points.
  void MoveLens(double x, double y);
  /// One step through 2×, 4×, 8×; positive magnifies more. False at either end.
  bool StepLens(int direction);
  double LensMagnification() const;
  /// 0: the chart nearest the lens scale; 1: the main view's chart, resampled.
  int LensChartMode() const;
  void SetLensChartMode(int mode);
  /// The scale and product the lens draws, "1:250,000 · cadrg TPC"; "" while hidden.
  std::string LensLabel() const;
  bool HasLensFrame() const;
  int LensFrameWidth() const;   ///< pixels
  int LensFrameHeight() const;  ///< pixels
  /// Copies the lens frame (RGBA8, premultiplied) into `out`; false when there
  /// is none or it does not fit. The collar is composed into it: inside the
  /// circle the lens, across the collar a warped blend into the main frame,
  /// transparent beyond. A drag or pan recomposes it (`HostTick::lens_frame`).
  bool CopyLensFrame(uint8_t* out, size_t capacity) const;
  /// The lens frame's side in points. The circle is centred in it; the rest
  /// is margin for the collar.
  double LensFrameSide() const;

  // MARK: Ownship

  /// True once after `View ▸ Ownship…`; then show or raise the Ownship window.
  bool TakeOwnshipRequest();
  /// The Ownship window's contents. Re-read after `HostTick::ownship_changed`.
  HostOwnshipPanel OwnshipPanel() const;
  /// The playback speeds the window offers, and their labels ("10×").
  int OwnshipRateCount() const;
  std::string OwnshipRateLabel(int index) const;
  /// Sets the replay rate to `OwnshipRateLabel(index)`'s and saves it.
  void SetOwnshipRate(int index);
  /// Moves the replay clock (seconds since 1970-01-01 UTC), clamped to the
  /// slider range; every replay map jumps there.
  void SeekReplay(double time_s);
  /// Plays or pauses the replay clock; play from the end starts again.
  void SetReplayPlaying(bool playing);

  // MARK: Status bar

  std::string StatusScale() const;     ///< "1:50,000"
  std::string StatusProduct() const;   ///< "cadrg GNC", or "" when none
  std::string StatusMessage() const;   ///< e.g. the end of the raster ladder
  std::string StatusPosition() const;  ///< the position under the cursor, or ""
  /// The terrain height under the cursor, "1,234 ft", or "" without DTED there.
  std::string StatusElevation() const;
  /// The left-hand slot: map and overlay feedback, then the map's own message.
  std::string StatusFeedback() const;

 private:
  friend void ::fv_desk_host_retain(DeskHost*);
  friend void ::fv_desk_host_release(DeskHost*);
  struct Impl;

  DeskHost();
  ~DeskHost();

  std::atomic<int> refs_{1};
  std::unique_ptr<Impl> impl_;
};

}  // namespace desk
}  // namespace fv
