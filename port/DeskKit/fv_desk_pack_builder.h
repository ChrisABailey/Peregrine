// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fv_desk_pack_builder.h — the model behind Tools ▸ Build Pippin Pack….
///
/// `PackBuilderModel` is the dialog's state: a `pack::PackJob` edited field by
/// field, saved and reopened as a `.ppjob`, plus the open feature overlays the
/// desk offers and the catalog's elevation cover over the area. Map styles,
/// layer styles and elevation sources come from Peregrine's own state when a
/// job is built or saved. `AoiOverlay` draws the
/// area of interest and edits it with the mouse while `AoiEditor` is the
/// active editor. `PackBuildJob`
/// runs `pack::BuildPack` on a thread of its own. Format and decisions:
/// port/pack-builder-plan.md.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "fv_pack_build.h"
#include "fv_pack_ini_schema.h"
#include "fv_pack_job.h"
#include "fv_pack_sources.h"
#include "fv_pack_tides.h"
#include "fvkit/app/capabilities.h"
#include "fvkit/app/editor.h"
#include "fvkit/overlay/overlay.h"
#include "fvkit/proj.h"

namespace fv {

class Catalog;
class IFeatureLayer;
class OverlayManager;

namespace desk {

class UserSettings;

/// The hidden overlay type that carries the area of interest while the builder is open.
inline constexpr char kPackAoiTypeId[] = "peregrine.pack_aoi";

/// The user setting naming the OSM style Peregrine draws with; a pack's light style.
inline constexpr char kOsmStyleKey[] = "osm.style";
/// The user setting naming the dark OSM style a pack carries; empty is the shipped
/// one. Peregrine reads it only for packs; the map itself switches to a dark
/// style only inside a pack session.
inline constexpr char kOsmStyleDarkKey[] = "osm.style_dark";

/// User settings naming the tilemaker binary and the directory it runs in, for
/// every tile build from an .osm.pbf (catalog coverage and packs); shown on Map
/// Options > OpenStreetMap. "" leaves `pack::PackBuildOptions`' fallbacks.
inline constexpr char kPackTilemakerKey[] = "osm_tiles.tilemaker";
inline constexpr char kPackTilemakerDirKey[] = "osm_tiles.tilemaker_dir";

/// The catalog's elevation over an area: the sources a build takes and the
/// share of the area their coverage rectangles reach.
struct PackElevationCover {
  std::vector<std::string> sources;  ///< DTED and lidar folders, lidar first
  bool lidar = false;                ///< a lidar source is among `sources`
  bool dted = false;                 ///< a DTED source is among `sources`
  double covered = 0;                ///< share of the area, 0..1
};

/// What an open feature overlay does in the pack.
enum class PackRole : int {
  kNotInPack = 0,
  kLayerOn = 1,   ///< a read-only layer, on when the pack is first opened
  kLayerOff = 2,  ///< a read-only layer, off when the pack is first opened
  kPoints = 3,    ///< converted into the pack's .fvpoints
};

/// An open overlay the pack can take, and the roles it allows besides `kNotInPack`.
struct PackOverlayOffer {
  std::string path;
  std::string table;  ///< GeoPackage table; empty for a whole file
  std::string label;  ///< the overlay's name
  bool can_layer = false;
  bool can_points = false;
};

/// One row of the builder's overlay list.
struct PackOverlayRow {
  std::string path;
  std::string table;
  std::string label;  ///< the overlay's name, or the file name when it is not open
  PackRole role = PackRole::kNotInPack;
  bool can_layer = false;
  bool can_points = false;
  bool open = true;  ///< false for a job entry whose overlay is not open
};

/// Remembers, per feature layer and revision, whether it holds points only.
class PointOnlyCache {
 public:
  /// True when `layer` holds at least one feature and every one is a Point or MultiPoint.
  bool PointsOnly(const std::shared_ptr<IFeatureLayer>& layer);

 private:
  struct Entry {
    std::weak_ptr<IFeatureLayer> layer;
    uint64_t revision = 0;
    bool points_only = false;
  };
  std::vector<Entry> entries_;
};

/// The open overlays a pack can take, top of the stack first, one per file and
/// table: feature layers read from a .gpkg, .geojson or .json file (a layer,
/// or Points when they hold points only) and point overlays saved as .fvpoints
/// (Points only). Only overlays whose extent meets `bounds`; none without a
/// valid area. `cache` may be null.
std::vector<PackOverlayOffer> OpenPackOverlays(const OverlayManager& overlays, const pack::PackBounds& bounds,
                                               PointOnlyCache* cache = nullptr);

/// The catalog's DTED and lidar data sources with coverage intersecting
/// `bounds`, lidar first, and the share of `bounds` their coverage rectangles
/// reach, sampled at 64x64 cell centres. Nodata inside a frame is not seen.
PackElevationCover CatalogElevationCover(const Catalog& catalog, const pack::PackBounds& bounds);

/// Tiles over `bounds` across zooms `min_zoom`..`max_zoom`: an upper bound on what the cut copies.
int64_t EstimateTiles(const pack::PackBounds& bounds, int min_zoom, int max_zoom);

/// A snapshot of a running or finished build.
struct PackBuildProgress {
  double fraction = 0;
  std::string step;  ///< what `BuildPack` reported last
  bool finished = false;
};

/// Builds one pack on a worker thread.
class PackBuildJob {
 public:
  /// Starts building `job` into `out_dir`.
  PackBuildJob(pack::PackJob job, pack::PackDefaults defaults, std::string out_dir,
               pack::PackBuildOptions options);
  /// Cancels and joins.
  ~PackBuildJob();
  PackBuildJob(const PackBuildJob&) = delete;
  PackBuildJob& operator=(const PackBuildJob&) = delete;

  PackBuildProgress Progress() const;
  /// Stops at the next progress report; the partial pack is removed.
  void Cancel();
  void Wait();

  /// Valid once `Progress().finished`. kInterrupted after a cancel.
  Status result() const;
  pack::PackReport report() const;
  /// Lines for the user: where the pack went and what it holds, or why it failed.
  std::string Summary() const;

 private:
  void Run();

  const pack::PackJob job_;
  const pack::PackDefaults defaults_;
  const std::string out_dir_;
  const pack::PackBuildOptions options_;
  std::atomic<bool> cancel_{false};

  mutable std::mutex mu_;
  PackBuildProgress progress_;
  Status result_ = Status::Ok();
  pack::PackReport report_;

  std::thread worker_;
};

/// Finds the NOAA tide station for an area (`pack::ResolveTideStation`) on a worker thread.
class TideStationLookup {
 public:
  TideStationLookup(pack::PackBounds bounds, std::string station, pack::NoaaTideOptions options);
  /// Joins; a request in flight runs to its timeout.
  ~TideStationLookup();
  TideStationLookup(const TideStationLookup&) = delete;
  TideStationLookup& operator=(const TideStationLookup&) = delete;

  bool finished() const;
  void Wait();
  /// Valid once `finished()`.
  Status result() const;
  pack::TideStationChoice choice() const;
  const pack::PackBounds& bounds() const { return bounds_; }
  const std::string& station() const { return station_; }

 private:
  const pack::PackBounds bounds_;
  const std::string station_;
  const pack::NoaaTideOptions options_;

  mutable std::mutex mu_;
  bool finished_ = false;
  Status result_ = Status::Ok();
  pack::TideStationChoice choice_;

  std::thread worker_;
};

/// The Build Pippin Pack dialog's state. UI thread only.
/** A settings page as the editor lists it. */
struct PackSettingsPage {
  std::string id;
  std::string title;
  bool available = true;  ///< false when the job lacks the input the page needs
  std::string note;       ///< why it is unavailable
};

/** One pippin.ini setting as the editor shows it. */
struct PackSetting {
  const pack::IniKeySpec* spec = nullptr;
  std::string text;          ///< the value as a field shows it (no quotes); "" when unset
  bool set = true;           ///< false for an optional key left unset
  bool overridden = false;   ///< the job sets it; Reset returns it to the pack's own value
  std::vector<pack::IniChoice> choices;  ///< allowed values for this job, quotes removed
};

class PackBuilderModel {
 public:
  /// Measures the elevation over an area; null leaves the job's `elevation` as it is.
  using ElevationFinder = std::function<PackElevationCover(const pack::PackBounds&)>;

  /// `defaults` fills what a job leaves unnamed when it is built.
  explicit PackBuilderModel(pack::PackDefaults defaults, ElevationFinder elevation = nullptr);
  PackBuilderModel(const PackBuilderModel&) = delete;
  PackBuilderModel& operator=(const PackBuilderModel&) = delete;

  /// The job as the form shows it. Paths are absolute.
  const pack::PackJob& job() const { return job_; }
  /// What a job's empty fields are built with.
  const pack::PackDefaults& defaults() const { return defaults_; }
  /// The text an empty field shows for the default file `path`:
  /// "Peregrine default (<file name>)", or "" when there is no default.
  static std::string DefaultText(const std::string& path);
  /// Replaces the whole job (the dialog's fields). Measures the elevation again.
  void SetJob(pack::PackJob job);
  /// The area alone, as the AOI editor and the W/S/E/N fields set it. An
  /// inverted box is put in order; a degenerate one is still stored.
  void SetBounds(const pack::PackBounds& bounds);
  const pack::PackBounds& bounds() const { return job_.bounds; }

  /// Reads a `.ppjob`; the model is unchanged on failure. The file's
  /// `include_elevation` is kept as the user's choice.
  Status Open(const std::string& path);
  /// Takes Peregrine's state (`TakeAppState`), writes the job to `path` and
  /// remembers it as the job's file.
  Status Save(const std::string& path);
  /// The file the job came from or was last saved to; empty for a new job.
  const std::string& job_path() const { return job_path_; }
  /// True when the job has changed since it was opened or saved.
  bool dirty() const { return dirty_; }

  // MARK: Tiles and roads from the catalog (PB-D21)

  /// Lists the catalogued OSM extracts catalog mode chooses from.
  using ExtractFinder = std::function<std::vector<pack::OsmExtract>()>;
  /// Sets where catalog mode looks (the user's catalog) and resolves again.
  /// Null offers no extracts.
  void SetExtractFinder(ExtractFinder finder);
  /// Replaces the job with an empty one in `mode`; not dirty, no job file.
  void NewJob(pack::SourcesMode mode);
  pack::SourcesMode sources_mode() const { return job_.sources_mode; }
  /// Catalog mode resolves the tiles and roads at once; manual leaves the
  /// paths the job holds for the user to change.
  void SetSourcesMode(pack::SourcesMode mode);
  /// The last resolution; `kNoArea` in manual mode or without an area.
  const pack::SourceResolution& sources() const { return sources_; }
  /// Re-reads the extracts and resolves again where the job's paths no longer
  /// hold (`pack::ApplyCatalogSources`). Call when the catalog changes.
  void RefreshSources();
  /// The read-only sources line: "OpenStreetMap: kiawah.osm.pbf — tiles
  /// current", or the shortfall. "" in manual mode or without an area.
  std::string SourcesText() const;
  /// True when the chosen extract's tiles are missing or stale.
  bool NeedsTileBuild() const {
    return job_.sources_mode == pack::SourcesMode::kCatalog && sources_.NeedsTileBuild();
  }

  // MARK: Feature overlays (PB-D25)

  /// The overlay stack the offers and the build-time snapshot read; null
  /// leaves both to `SetOverlayOffers` and the job as it is. Not owned.
  void SetOverlays(const OverlayManager* overlays);
  /// Reads the offers from the overlays (`OpenPackOverlays` over the area).
  void RefreshOverlayOffers();
  /// Sets the open overlays on offer. The same list again changes nothing.
  void SetOverlayOffers(std::vector<PackOverlayOffer> offers);
  const std::vector<PackOverlayOffer>& overlay_offers() const { return overlay_offers_; }
  /// The offers with their roles in the job, then each job entry whose
  /// overlay is not open, with its role. A row not open allows only roles of
  /// its own kind (layer on or off, or Points) and `kNotInPack`, which drops
  /// it from the job and the list.
  std::vector<PackOverlayRow> OverlayRows() const;
  /// Gives row `row` a role. kInvalidArg, with no change, for a role the row
  /// does not allow or a second Points.
  Status SetOverlayRole(size_t row, PackRole role);

  // MARK: Map styles (PB-D24)

  /// The read-only styles line: "Light: <file> · Dark: <file>", each
  /// "Peregrine default (<file>)" when it is the shipped one.
  std::string StylesText() const;

  // MARK: Route weights

  /// The read-only route weights line: "Route weights: as shipped", or
  /// "Route weights: adjusted for bicycle, foot" naming, sorted, the profiles
  /// the route key's adjustments change in the job's rules.
  std::string RulesAdjustmentText() const;

  // MARK: Elevation

  /// True when the graph is built with heights.
  bool include_elevation() const { return job_.include_elevation; }
  /// Sets the box; from then on it no longer follows the area's coverage.
  void SetIncludeElevation(bool on);
  /// The catalog's elevation over the area, as last measured; empty without a finder.
  const PackElevationCover& elevation_cover() const { return elevation_cover_; }
  /// The read-only elevation line: "Lidar and DTED cover 100% of the area",
  /// "No elevation over the area", or "Draw the area first". "" without a finder.
  std::string ElevationText() const;

  /// A generation that moves on every change; a shell compares it to know when to re-read.
  uint64_t generation() const { return generation_; }

  // MARK: pippin.ini settings (the [pack] keys of the schema)

  /// False when the defaults name no readable schema; the settings are then empty.
  bool has_settings() const { return schema_loaded_; }
  const pack::IniSchema& settings_schema() const { return schema_; }
  /// Every settings page, available or not, in schema order.
  std::vector<PackSettingsPage> SettingsPages() const;
  /// The settings on one page, in schema order.
  std::vector<PackSetting> Settings(const std::string& page) const;
  /// One setting by dotted key; `spec` is null for a key that is not a pack setting.
  PackSetting Setting(const std::string& key) const;
  /// Sets a pack key from a field's text. kInvalidArg with the reason when it does
  /// not fit. The pack's own value removes the override; "" unsets an optional key.
  Status SetSetting(const std::string& key, const std::string& text);
  /// Drops the job's override, returning the key to the pack's own value.
  void ResetSetting(const std::string& key);

  // MARK: Tides from NOAA (PB-D23)

  /// True when the build fetches the tide table from NOAA instead of copying `job().tides`.
  bool tides_noaa() const { return job_.tides_noaa; }
  /// Turning it off keeps `job().tides`, so the file row comes back as it was.
  void SetTidesNoaa(bool on);
  /// The job's NOAA station id; "" takes the nearest to the area's centre.
  const std::string& tides_station() const { return job_.tides_station; }
  /// Surrounding spaces are dropped.
  void SetTidesStation(const std::string& id);
  /// Transport, clock and request pacing for the station lookup and the build.
  /// The default transport is libcurl where the build has it, else none.
  void SetTideOptions(pack::NoaaTideOptions options);
  const pack::NoaaTideOptions& tide_options() const { return tide_options_; }
  /// Returns the tide cache directory, read at each lookup and build; it
  /// replaces `tide_options().cache_dir`. Null keeps the options' own.
  using TideCacheFinder = std::function<std::string()>;
  void SetTideCacheFinder(TideCacheFinder finder);
  /// Takes a finished station lookup into the model; true (and a change) when one landed.
  /// The shell calls it on its tick.
  bool PollTideStation();
  /// Blocks until the running lookup finishes, then polls it.
  void WaitTideStation();
  /// True while a lookup for the current area and station runs.
  bool TideStationPending() const { return tide_lookup_ != nullptr; }
  /// The station the build will fetch, once a lookup has found it.
  const std::optional<pack::TideStationChoice>& tide_station() const { return tide_choice_; }
  /// The station line: "Kiawah River Bridge (8667062), 5.8 km from the area's
  /// centre", "Finding the NOAA tide station…", or why there is none. "" when
  /// NOAA tides are off or there is no area.
  std::string TideStationText() const;

  // MARK: Checks and cost

  /// What stops a build, one line each; empty when the job can be built.
  std::vector<std::string> Problems() const;
  /// What the user should know before a build but does not stop it, one line each.
  std::vector<std::string> Warnings() const;
  /// `EstimateTiles` over the job's zoom range; 0–14 where it is unset.
  int64_t EstimatedTiles() const;
  /// The cost line the dialog shows under the area: the tile estimate, and
  /// that tilemaker builds the tiles when the source is an .osm.pbf. "" without an area.
  std::string EstimateText() const;

  // MARK: Tiles from .osm.pbf

  /// True when the job's tiles source is an .osm.pbf or .osm that tilemaker builds from.
  bool TilesFromOsm() const { return job_.TilesFromOsm(); }
  /// Where `kPackTilemakerKey` and `kPackTilemakerDirKey` are kept; null keeps
  /// them in the model. The OSM style keys are read from here too; without
  /// it the job's own styles are built. Not owned.
  void SetUserSettings(UserSettings* user);
  /// The tilemaker binary and resources directory passed to every build; "" for the fallbacks.
  std::string tilemaker() const;
  std::string tilemaker_dir() const;
  void SetTilemaker(const std::string& path);
  void SetTilemakerDir(const std::string& dir);

  // MARK: Building

  /// Starts building into `out_dir` (zip beside it when `zip`). kInvalidArg
  /// with the first problem when the job cannot be built; kUnsupported while
  /// a build is running. The job takes Peregrine's state first (`TakeAppState`).
  Status StartBuild(const std::string& out_dir, bool zip);
  /// Fills the job from Peregrine's state, as a build and a save do: the map
  /// styles from the OSM style settings, the route key's adjustments
  /// (`RuleAdjustments`), for each layer whose overlay is open
  /// its name and in-memory style, in stack order, and with an elevation
  /// finder the catalog's sources over the area, or none with the box off.
  void TakeAppState();
  /// The running or last finished build; null before the first.
  const PackBuildJob* build() const { return build_.get(); }
  void CancelBuild();
  bool Building() const;

  /// Called after every change to the job or the offers.
  int AddListener(std::function<void()> fn);
  void RemoveListener(int id);

 private:
  void Changed();
  /// Measures the area's elevation; until the user sets the box it follows the cover.
  void RefreshElevation();
  /// Resolves a catalog-mode job against `extracts_`; true when its paths changed.
  bool ResolveSources();
  /// What the pack gets for a key without an override: derived from the job, the
  /// schema default, or nothing (an unset optional key).
  std::optional<std::string> BaseLiteral(const pack::IniKeySpec& spec) const;
  /// Profile names of the job's rules file, or the default rules.
  std::vector<std::string> Profiles() const;
  bool HasInput(const std::string& input) const;
  /// The route key's per-profile adjustments in the user settings, as
  /// overrides on the job's rules (else the default rules). Profiles the
  /// rules lack, positions they reject, and positions that change nothing
  /// are left out.
  std::map<std::string, routing::ProfileOverrides> RuleAdjustments() const;
  /// The OSM style setting `key`: its path, or "" when unset or the shipped `shipped`.
  std::string StyleSetting(const char* key, const std::string& shipped) const;
  /// Starts, keeps or drops the station lookup to match the job.
  void UpdateTideLookup();
  /// The options with the finder's cache directory.
  pack::NoaaTideOptions EffectiveTideOptions() const;

  pack::PackDefaults defaults_;
  ElevationFinder elevation_finder_;
  ExtractFinder extract_finder_;
  std::vector<pack::OsmExtract> extracts_;  ///< as last read through `extract_finder_`
  pack::SourceResolution sources_;
  pack::PackJob job_;
  std::string job_path_;
  bool dirty_ = false;

  const OverlayManager* overlays_ = nullptr;
  PointOnlyCache point_cache_;
  std::vector<PackOverlayOffer> overlay_offers_;
  PackElevationCover elevation_cover_;
  /// The user set the box, or the job came from a file; it no longer follows the cover.
  bool elevation_chosen_ = false;

  std::unique_ptr<PackBuildJob> build_;

  pack::NoaaTideOptions tide_options_;
  TideCacheFinder tide_cache_finder_;
  std::unique_ptr<TideStationLookup> tide_lookup_;
  /// Lookups for an earlier area or station, kept until their threads end.
  std::vector<std::unique_ptr<TideStationLookup>> stale_tide_lookups_;
  /// What the last finished lookup was for, and what it found.
  bool tide_known_ = false;
  pack::PackBounds tide_key_bounds_;
  std::string tide_key_station_;
  Status tide_status_ = Status::Ok();
  std::optional<pack::TideStationChoice> tide_choice_;

  UserSettings* user_ = nullptr;
  std::string tilemaker_;      ///< used while there is no `user_`
  std::string tilemaker_dir_;

  pack::IniSchema schema_;
  bool schema_loaded_ = false;
  mutable std::string profiles_path_;
  mutable std::vector<std::string> profiles_;

  uint64_t generation_ = 0;
  int next_listener_ = 1;
  std::vector<std::pair<int, std::function<void()>>> listeners_;
};

/// Draws the area of interest and edits it with the mouse while it holds edit
/// focus: a drag from outside the box draws a new one, a drag on a corner or
/// edge handle resizes it, a drag inside moves it. Escape cancels a drag.
class AoiOverlay : public Overlay, public app::EditTarget, public app::EditHint {
 public:
  /// The handle reach in surface pixels.
  static constexpr int kHandlePx = 6;

  /// Neither is owned; both must outlive the overlay.
  AoiOverlay(PackBuilderModel& model, OverlayManager& overlays);

  app::EditTarget* AsEditTarget() override { return this; }
  app::EditHint* AsEditHint() override { return this; }

  Status OnDraw(const MapProjection& proj, ICanvas& canvas) override;
  bool OnMouseDown(const MouseEvent& e) override;
  bool OnMouseMove(const MouseEvent& e) override;
  bool OnMouseUp(const MouseEvent& e) override;
  bool OnKeyDown(const KeyEvent& e) override;

  void EnterEditFocus() override { focused_ = true; }
  void ReleaseEditFocus() override;
  std::string EditHintAt(PixelPoint p) override;

  bool dragging() const { return drag_ != Part::kNone; }
  bool has_projection() const { return have_proj_; }

 private:
  /// What a press grabs. Corners and edges name the sides they move.
  enum class Part { kNone, kNew, kMove, kW, kE, kS, kN, kSW, kSE, kNW, kNE };

  Part PartAt(PixelPoint p) const;
  bool ToGeo(const MouseEvent& e, GeoPoint* g) const;

  PackBuilderModel& model_;
  OverlayManager& overlays_;
  MapProjection proj_;
  bool have_proj_ = false;
  bool focused_ = false;

  Part drag_ = Part::kNone;
  GeoPoint press_;
  pack::PackBounds origin_;
};

/// The tool state for `kPackAoiTypeId`; editing happens in `AoiOverlay`.
class AoiEditor : public app::OverlayEditor {
 public:
  Status Activate() override { return Status::Ok(); }
  Status Deactivate() override { return Status::Ok(); }
  bool AutoEnterOnCreate() const override { return true; }
};

}  // namespace desk
}  // namespace fv
