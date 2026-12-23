# Pack Builder plan (PB) — build a Pippin data pack for any area, and swap packs in Pippin

**Status: APPROVED, 2026-12-08.** PB-D1–PB-D4, PB-D6, PB-D12 and PB-D13 decided by Chris
2026-12-08; PB-D5, PB-D7–PB-D11 approved 2026-12-08; PB-D14 and PB-D15 decided 2026-12-09. Supersedes Pippin plan RG1 ("more than one region in one app — NOT PLANNED").

## Goal

A Peregrine tool that turns an area of interest (AOI) and a set of source files into a complete
Pippin data pack, and a Pippin that loads whichever pack the user has installed, so one app works
anywhere. A pack holds:

| File | Made from | v1 |
|---|---|---|
| `<name>.mbtiles` | an existing large `.mbtiles` (e.g. `us-south.mbtiles`), cut to the AOI | yes |
| `<name>.fvroad` | an `.osm.pbf`, routed by the Routing library over the AOI, with heights from any DTED or lidar over it | yes (PB2) |
| `<name>.fvpoints` | point features inside the AOI from `.gpkg`, `.geojson` and `.fvpoints` sources | yes |
| `style.json`, `style-dark.json` + sprite sheets | style files the user picks; no editor | yes |
| `route-weights.json` | a rules file the user picks (default: `port/Routing/rules/route-weights.json`) | yes |
| `pippin.ini` | the tracked template with the region keys set | yes; full editor is PB8 |
| `tides.json`, fonts | tide table optional (PB-D7); DejaVu + licence always | font yes |

Today the same work is `stage_data.py`'s hand-written `REGIONS` tables plus `build_region.py` and
`mbtiles_cut.py`. They stay the build of record for the packs the apps ship (PB-D16); the
builder makes new packs, and a tracked job file per region (PB-D9) is checked against them (PB10).

## Decisions

| Id | Topic | Decision |
|---|---|---|
| PB-D1 | Home | **Peregrine Tools menu**, built-in tool `tools.pack_builder` ("Build Pippin Pack…"). Headless C++ core in a new `port/PackBuilder` library with a CLI; DeskKit model and job in the style of `EncImportJob`; mac UI first, GTK by a Linux brief. (Chris, 2026-12-08) |
| PB-D2 | Tile source, v1 | **Cut an existing `.mbtiles`**: tiles that intersect the AOI are copied byte for byte, no external tools. `.osm.pbf` → osmium + tilemaker is a later source option (PB9). (Chris, 2026-12-08) |
| PB-D3 | Delivery | **`.pippinpack` file** (zip) imported through Files, AirDrop or the share sheet. Pippin keeps several, one active, switched in Settings; a default pack stays bundled. (Chris, 2026-12-08) |
| PB-D4 | Shipping apps | **One codebase, preloaded pack.** Bike Kiawah and Bike ATL are the general app with their pack bundled as the default, under their own bundle id and name (`PP_BUNDLE_ID` already does this). Users can import other packs. (Chris, 2026-12-08) |
| PB-D5 | Pack layout | *Proposed.* A pack is today's `Data/` directory plus a `pack.json` manifest: id, display name, AOI bounds, format version, builder version, created time, and each file's size and SHA-256. Every path in `pippin.ini` stays pack-relative. `.pippinpack` is that directory zipped. A pack staged by `stage_data.py` becomes valid by adding the manifest. |
| PB-D6 | Points from feature layers | Sources are `.gpkg`, `.geojson` and `.fvpoints` (Chris, 2026-12-08). Point and MultiPoint features inside the AOI (`IFeatureLayer::Query`); lines and areas are skipped and counted in the report. **No field-mapping UI**: fields map by name, ignoring case (name/title, phone/tel, url/website, remarks/description/notes, category/type); anything else is dropped. Shape, colour and icon come from the layer's style, falling back to the starter palette. Several sources merge into one `.fvpoints`. A mapping can still be written by hand in the `.ppjob`. |
| PB-D7 | `pippin.ini` in v1 | *Proposed.* Start from the tracked `port/apps/Pippin/pippin.ini`, keeping its comments. Set the region keys (`pippin.mbtiles`, `pippin.home_bounds` = AOI, `points.seed`, `osm.style`, `osm.style_dark`, `routing.graph`, `routing.rules`, `wind.lat/lon` = AOI centre, `search.initial_text` empty). Drop the `[tides]` and `[beach]` sections and `movingmap.demo_track` unless their files are supplied. The same key-must-exist check as `region_ini` applies. |
| PB-D8 | Road graph | *Proposed.* Built in-process from an `.osm.pbf` by the Routing reader, with an AOI filter that keeps whole ways crossing the edge (osmium's `complete_ways`). Options match `fvgraph build` (access honoured, `--beach`). No osmium needed. |
| PB-D12 | Elevation | **Use elevation whenever the area has it** (Chris, 2026-12-08). Elevation sources are DTED trees and lidar GeoTIFF folders (what `fvgraph --dem` reads). The job lists them explicitly, and the builder also offers every elevation source in Peregrine's map catalog that intersects the AOI, ticked by default. The graph is built with node heights and per-arc climb, so `route-weights.json`'s hill penalty and Pippin's "Avoid hills" and route profile work. The report gives the share of the AOI covered and of nodes sampled versus interpolated; a pack with no elevation says so in its manifest, and Pippin hides the hill controls. Where sources overlap, lidar wins over DTED. |
| PB-D13 | Open a pack in Peregrine | **Peregrine opens a pack to test it** (Chris, 2026-12-08). File ▸ Open Pippin Pack… (folder, `pack.json` or `.pippinpack`) and the builder's "Build and Open". It starts a pack session: the base map is the pack's `.mbtiles` drawn with its light or dark style (following the app appearance), its `.fvpoints` opens as a point overlay, `routing.graph` and `routing.rules` come from the pack so the Route tool and search use its data, and the view goes to `home_bounds`. The pack's values override the user's settings only for the session; Close Pack restores them. |
| PB-D14 | Feature layers in packs | **Read-only feature layers beside one editable points layer** (Chris, 2026-12-09). A pack may carry GeoPackage layers under `layers/` that add to the base map (e.g. cafes and restaurants, or detail on land for Osprey). They are drawn with their own stored style (`layer_styles`, FO-D5), never edited in Pippin or Osprey; the user's `.fvpoints` stays the only read/write layer. The menu offers **one switch per layer** (on/off remembered per pack), and the entry is absent when the pack has no layers. A layer that is on is searched; a layer that is off is not. The builder **only clips existing `.gpkg`/`.geojson` files to the AOI**: features that intersect it are kept whole, schema and style unchanged. **No OSM or other importer in PB12**; building layers from other sources (possibly OGR) is a later tool. Osprey reads layers the same way, and Osprey's Charleston staging may add one layer (PB12d), an exception to PB-D16 for Charleston only. |
| PB-D15 | Mac app from Pippin | **Mac Catalyst** build of the Pippin target (Chris, 2026-12-09). A Mac desktop app built from Pippin's code, for viewing and testing packs as a rider would see them: UIKit and PippinKit compile unchanged, the SwiftUI views sit in a window with a pack sidebar, and packs are imported by Open and drag-and-drop. The other route, a native AppKit/SwiftUI macOS target over PippinKit, was not taken: it costs a second view layer. |
| PB-D16 | Shipping packs | **`stage_data.py` stays the build of record for every pack an app ships**, Bike Kiawah first: a map-data refresh must rebuild it identically. Pack builder work does not change what it stages, and no region moves to `fvpackbuild` as part of any PB session. Moving one is a separate decision for Chris, and only after PB10 reports no differences for that region. (Chris, 2026-12-09) |
| PB-D17 | OSM sources in the map catalog | **The catalog indexes `.osm.pbf` files and builds an `.mbtiles` for each one** (Chris, 2026-12-10). A coverage scan records each `.osm.pbf` as an `osm` source right away, with coverage from the header bounding box (one full read only when the header has none), and marks its tiles *missing*, *stale* or *current*. Tile builds run as a background catalog job after the scan, never inside it, with progress and cancel; tilemaker writes `<stem>.mbtiles.partial` and renames it when done, so a cancelled build leaves nothing catalogued. Output goes beside the pbf when that folder is writable, otherwise into a tile cache folder the catalog knows. The derived `.mbtiles` is the drawable form of the pbf's row, not a second source. A `.mbtiles` without provenance rows (below) is hand-built and indexed as it is today, never overwritten. |
| PB-D18 | Derived tile provenance | **Provenance lives in the `.mbtiles` metadata table** (Chris, 2026-12-10): rows `fv_source` (pbf path), `fv_source_size`, `fv_source_mtime`, `fv_source_hash`, `fv_profile` (Lua file name). A file that moves, or a pbf whose name changes with each download (`us-south-261129.osm.pbf`), is still matched to its tiles. Staleness check: size and mtime equal to the recorded ones → current, no hashing; otherwise hash the pbf: same hash → current (rewrite size and mtime), different → stale and rebuilt. The hash is a 64-bit non-cryptographic one (xxHash64, written under `port/`; `third_party` has none and `fv_pack_sha256` is too slow for 4 GB on every change). |
| PB-D19 | Tile profile | **One Map Options setting names the tilemaker Lua profile**, default the tracked `process-peregrine.lua` (Chris, 2026-12-10). Changing it in the UI asks whether to regenerate the derived tile sets now; yes queues every derived set for rebuild, no leaves them until the next coverage scan finds the recorded `fv_profile` differs. `config-peregrine.json` is treated the same way (Chris, 2026-12-10): a Map Options setting with the tracked file as default, recorded as `fv_config`; changing it asks to regenerate; a differing recorded name marks the set stale (no recorded `fv_config` = default). The profile file's contents are not tracked: whoever edits the Lua in place deletes the derived `.mbtiles` and regenerates coverage. The light/dark styles must suit the profile's layer schema; that is the user's responsibility when they change it. |
| PB-D20 | Road graphs and the catalog | **No road graph is built at catalog time** (Chris, 2026-12-10). A whole-region graph (us-south) is large and no pack wants it; the pack builder already clips one from the pbf (us-south → Kiawah 151 s, 24 MB peak, PB2). The catalog only records that the pbf exists and what it covers. If 151 s becomes a nuisance, cache clipped graphs keyed by pbf hash and AOI; never precompute whole regions. |
| PB-D21 | Automatic pack sources | **The pack builder takes tiles and roads from the catalog** (Chris, 2026-12-10). It picks the smallest catalogued pbf whose coverage contains the whole AOI, cuts that pbf's derived `.mbtiles` for the tiles (PB-D2, fast) and clips the same pbf for the graph (PB2), so both come from one extract, checked by the tile set's `fv_source_hash`. No pbf containing the AOI (none, partial cover, or an AOI across two extracts) is an error naming the shortfall; a pbf whose tiles are missing or stale is an error that offers to build them. The resolved paths are written into the `.ppjob` and kept until the AOI changes or a file is gone, so a saved job builds the same on another machine; the user can still pick sources by hand. In a pack session the builder reads the user's catalog, not the session's scratch catalog. |
| PB-D22 | Builder dialog defaults | **Tiles and Roads leave the dialog; styles and rules default to what Peregrine ships** (Chris, 2026-12-10). With PB-D21 the dialog shows one read-only line for the chosen pbf and its tile status instead of the Tiles and Roads pickers; a hand pick stays possible in the `.ppjob` and CLI. The style rows are labelled **Light Mode Map Style** and **Dark Mode Map Style**; Route Rules keeps its label. Superseded in part by PB-D24: the style fields start from the light and dark OSM styles Peregrine is drawing with. The shipped files are the fallback when Peregrine's own is a shipped one: an empty field means the shipped default, shown as "Peregrine default (<file>)" and resolved through `PackDefaults` at build time, so a `.ppjob` never stores a path inside the app bundle. Shipped defaults: light `osm-styles/peregrine-osm.json`, rules `pack-builder/route-weights.json` (already `PackDefaults::rules`), dark a new generic `port/Osm/styles/peregrine-osm-dark.json` (none ships today; only the Kiawah and Atlanta dark styles exist). |
| PB-D23 | Tides | **A "Tides from NOAA" check box, with a file for elsewhere** (Chris, 2026-12-10). Checked: the builder picks the nearest NOAA tide-prediction station to the AOI centre (CO-OPS metadata API), shows its name and id in the dialog (id editable), and at build time fetches high/low predictions for the current UTC year and the next four, writing `tides.json` in the `peregrine-tides/1` format that `fetch_tides.py` writes, with `[tides] station` set. *Approved (Chris, 2026-12-10):* no station within 25 km of the AOI is an error naming the nearest one; the fetch is C++ in `PackBuilder` over libcurl (already used by the web-features package), with the fetched table cached by station and span so a rebuild works offline. Unchecked: the existing Tide Table file row, for tables from other sources in the same format. Neither: no `[tides]` or `[beach]`, as today. |
| PB-D24 | The pack is what Peregrine shows | **Set up the map in Peregrine, then rubber-band the area and build** (Chris, 2026-12-10). The user picks OSM data, opens feature overlays, and iterates on styles, labels and display scales in Peregrine; the pack builder then takes all of that from the running app instead of asking for files. The dialog holds the area, the pack name, the few choices below, and the settings tabs (PB8). Each input comes from Peregrine's state at build time: tiles and roads from the catalogued pbf (PB-D21); light and dark map styles from the OSM styles Peregrine is using, edits included, with no style rows in the dialog; a missing light or dark style is a warning in the dialog (PB-D22); feature layers from the open overlays with their current styles, unsaved edits included; elevation from the catalog (PB-D26). |
| PB-D25 | Points and layers in the dialog | **One list of the open feature overlays, each with a role** (Chris, 2026-12-10), replacing PB3's points sources and PB12b's layer sources. Roles: *Not in pack* (default), *Layer, on at first*, *Layer, off at first* (PB-D14, read-only in Pippin), and *Points*, which at most one overlay may have and only an overlay holding nothing but points (`gpkg_geometry_columns` type POINT or MULTIPOINT; a generic GEOMETRY table is checked feature by feature); the role is not offered otherwise. **Points defaults to none**: the pack gets an empty `.fvpoints` the rider adds to. A Points overlay is converted as PB-D6 says and is not also a layer; fields that match no `.fvpoints` column become extra fields (PB-D27). Several points sources merging into one `.fvpoints` stays possible in the `.ppjob` and CLI only. |
| PB-D26 | Elevation in the dialog | **One check box, "Include elevation in routes"** (Chris, 2026-12-10), replacing PB-D12's list of sources. Checked: every DTED and lidar source in the catalog over the AOI is used, lidar first (PB-D12's rules unchanged). Before the build the dialog warns when part of the AOI has no elevation, giving the uncovered share, from catalog coverage; the build goes ahead, interpolating there as today. No elevation anywhere is a warning that the box will have no effect. Unchecked: no heights, the manifest says so, Pippin hides the hill controls. Default checked when any elevation covers the AOI. |
| PB-D27 | Adaptive point fields | **`.fvpoints` schema 4 declares extra fields** (Chris, 2026-12-10; the GeoPackage-based points format was considered and not taken). A `fields` table lists each extra field (key, label, type text/number/date/url/phone, order) and each point holds its values for them (one `extra` JSON text column on `points`). The fixed columns stay as they are. The builder maps a source field to a fixed column by PB-D6's name rules and declares every other field as an extra one, keeping the source's order and type. Pippin's point sheet shows the fixed fields, then the extra ones, editable on any point including new ones; text extras are searched. Peregrine's point form shows them the same way. Schema 1–3 files open unchanged and are saved forward as schema 4, as each earlier schema change did; packs and riders' edited copies already in the field keep working. |
| PB-D28 | Scale ranges | **DROPPED (Chris 2026-12-13): PB17a/b not built — limited use, and two interacting range settings would confuse users. Layer ranges and rule zooms stay independent, as now.** Original proposal: **The layer's hide above/below range is the outer limit; style rules draw only inside it** (Chris, 2026-12-10). Peregrine's style editor shows each rule's range as scale denominators with the zoom beside it, and greys out the part the layer range cuts off. A pack has one mechanism: the builder folds each layer's range into every rule's `minzoom`/`maxzoom` (the intersection), converting scale to zoom at the AOI's centre latitude, and writes no layer range. For the OSM base map, the pack carries the OSM map group's display-scale factor (`uniform_factor`) as a `pippin.ini` `[build]` key and Pippin draws tiles with it, so the base map shows the same detail at the same scale as in Peregrine. |
| PB-D29 | Reloading the map style | **DECIDED (Chris 2026-12-11, as proposed; built as PB18, a5882e6a).** Map Options › OpenStreetMap gets a **Reload** button beside the Style sheet file field, so the user can keep `style.json` open in an editor and see each saved change without picking the file again (the PB-D24 loop). Reload re-reads the light style (and `osm.style_dark` when a pack session draws with it) from the same path and redraws; the setting does not change. A file that no longer parses keeps the previous style drawn and reports the error. To confirm: the button is a generic additive `app::PropertySpec` action (a label and a callback shown after the field), so the GTK options window draws it too, rather than a Peregrine-only control. |
| PB-D9 | Job file | *Proposed.* The dialog's state is saved as `<name>.ppjob` (JSON: AOI, sources, field mappings, outputs, `pippin.ini` overrides). Reopening it rebuilds the pack; the CLI takes the same file. Kiawah, Atlanta, Charleston and Tampa have tracked `.ppjob` files, used as builder examples and by the parity check (PB10); they do not replace `stage_data.py` (PB-D16). |
| PB-D10 | Per-pack user data | *Proposed.* Routes, trips, the edited points copy and per-pack settings live under `Documents/Packs/<pack id>/`. Switching packs never mixes one area's routes into another. |
| PB-D11 | Validation | *Proposed.* One `ValidatePack` in `PackBuilder` (every `pippin.ini` path exists, sprite pairs complete, manifest hashes match, bounds are sane), ported from `stage_data.py`'s checks. The builder runs it after writing; Pippin runs it on import and refuses a pack that fails, with the reason. |

## Architecture

```
port/PackBuilder/          headless C++17, links fvkit, Routing, Osm (mbtiles), sqlite
  fv_pack_job.*            PackJob (the .ppjob model), parse/write JSON
  fv_pack_mbtiles_cut.*    AOI cut, port of mbtiles_cut.py (metadata.bounds rewritten)
  fv_pack_tilemaker.*      tiles from .osm.pbf: find and run tilemaker (PB9); fv_pack_process.* runs it
  fv_pack_points.*         feature layers → .fvpoints (schema from point_overlay.cpp)
  fv_pack_style.*          copy a style and the sprite pair its `sprite` names
  fv_pack_ini.*            template → pippin.ini (PB-D7)
  fv_pack_manifest.*       pack.json, ValidatePack (PB-D11)
  fv_pack_zip_writer.*     .pippinpack (deflate via zlib; ZipReader is in Enc)
  fv_pack_build.*          BuildPack(job, out_dir, progress, cancel) → PackReport
  tools/fvpackbuild.cpp    CLI: fvpackbuild job.ppjob [--out DIR] [--zip]
DeskKit/fv_desk_pack_builder.*   PackBuilderModel (form ↔ PackJob), AoiEditor, PackBuildJob
apps/Peregrine/…PackBuilderWindow.swift   sources dialog, progress, Reveal in Finder
apps/Pippin/…PPPackStore             bundled default + installed packs, active pack, import
```

The AOI editor is an `app::OverlayEditor`. Drag on an empty map to draw the rectangle; drag a
corner or edge handle to resize it; drag inside it to move it. The dialog's W/S/E/N fields and
the rectangle stay in sync. The editor shows the approximate tile and graph size so a user sees
the cost before building.

## Steps

| Step | Scope | Proof |
|---|---|---|
| PB1 | **Headless core** — **DONE 2026-12-08**: `PackBuilder` library and `fvpackbuild` CLI; mbtiles cut, points, styles + sprites + font, `pippin.ini`, manifest, `ValidatePack`, zip writer. No road graph yet (copied from a given `.fvroad` if one is named). | gtests: Kiawah cut tile-for-tile and metadata-identical to `mbtiles_cut.py`'s; points from a `.gpkg` and a `.geojson` fixture, only those inside the AOI; ini keys set, absent sections dropped; validation refuses a missing path and a half sprite pair. CLI builds a Kiawah pack that Pippin runs from `Data/` in the simulator. |
| PB2 | **Road graph** — **DONE 2026-12-08**: in-process from `.osm.pbf` with the AOI filter (PB-D8) and elevation from every DEM source over the AOI (PB-D12). | gtests: graph from the Kiawah extract with the filter matches `build_region.py`'s graph to the arc count; an Atlanta graph with `testdata/lidar` matches `fvgraph --dem` heights and climbs; a mixed lidar + DTED AOI takes lidar where both exist; timing on us-south recorded. |
| PB3 | **DeskKit** — **DONE 2026-12-08**: `PackBuilderModel`, AOI editor, `PackBuildJob` (worker, progress, cancel), the `tools.pack_builder` tool; open feature layers offered as point sources. | gtests: model ↔ `.ppjob` round trip; editor drag/resize/move in geo coordinates; job builds and cancels. |
| PB4 | **Peregrine mac UI** — **DONE 2026-12-08** (build by hand pending): Tools ▸ Build Pippin Pack…, sources sheet, AOI editing, progress, Reveal in Finder, Save/Open job. | By hand: draw an AOI over Kiawah, pick us-south.mbtiles, the pbf, a gpkg and the two styles, build; the result runs in Pippin. |
| PB4b | **Pack session in Peregrine** — **DONE 2026-12-08** (Atlanta route check by hand pending) (PB-D13): DeskKit `PackSession` (open, apply, close/restore), Open Pippin Pack…, Build and Open, light/dark style following the appearance. | gtests: opening a pack sets base map, points overlay, graph, rules and view, and closing restores the previous settings exactly; mac by hand: a route planned over the Atlanta pack climbs as `fvgraph route` says. |
| PB5 | **Linux brief** (LX-PB) in `port/linux-plan.md`, covering PB3–PB4b — **brief written 2026-12-08**; waits for the sync to reach Peregrine. | The Linux PR, back-ported before the next sync. |
| PB6 | **Pippin pack store** — **DONE 2026-12-08**: `PPPackStore` resolves the active pack (bundled default or installed); `MapModel` and `ViewportProbe` read through it; per-pack Documents data (PB-D10). | Simulator: a pack copied into the container becomes active and draws; routes stay with their pack. |
| PB7 | **DONE 2026-12-09** **Pippin import and switching**: `org.peregrine.pippinpack` UTI, open from Files/AirDrop/share, unzip, validate, activate; menu ▸ Map Packs (list, switch, delete; the bundled pack cannot be deleted). | Simulator: import Atlanta into a Kiawah build, switch both ways, delete; a corrupt pack is refused with its reason. |
| PB8 | **Full `pippin.ini` editor**: a schema (`port/apps/Pippin/pippin-ini.schema.json`: key, type, default, range, unit, help, page, tier) and Peregrine pages generated from it, as FO generates feature forms. Tiers, decided 2026-12-09 and marked in the template's comments: `[build]` keys come from the job and are not edited; `[pack]` keys (points.visible/show_labels, search.initial_text/frame_min_scale, routing.profile/legs/pick_radius_m, movingmap.symbol/size_px, beach.*, wind.*) get limited controls (profile = the rules file's profile names, legs offers only rhumb without a graph, symbol = fv.north/fv.ownship, numeric ranges); `[app]` keys (touch, animation, cache, startup states, min_course_speed_mps) have no UI and are written from the template unchanged. Read-but-untemplated keys: avoid_hills_penalty and walk_passable_below_m are in the template as comments; wind.headwind_warn_mps (legacy alias), movingmap.record_type (derived from the profile), record_split_gap_s, points.feature_hit_tolerance, display.mm_per_pixel stay out of the schema. Schema slice done 2026-12-09: `pippin-ini.schema.json` (63 keys + 2 optional, 5 pages, `untemplated` list), `fv_pack_ini_schema.*` (`ReadIniSchema`, `CheckIniValue`, `SameIniValue`, `ReadIniTemplateKeys` incl. commented keys, `ReadRuleProfiles`), `pack_ini_schema_test` 7 tests (template ↔ schema, values fit, defaults equal the template where the template value stands). Editor done 2026-12-09: `PackBuilderModel` settings (`SettingsPages`/`Settings`/`Setting`/`SetSetting`/`ResetSetting`; an override is kept only when it differs from the pack's own value — the schema default, or what `pack::JobDerivedIniValues` gives (initial text empty, wind point = area centre, now shared with `BuildPack`); profiles from the job's rules file; `roads` offered only with a graph, a held one listed as "(needs a road graph)"; Beach page needs beach arcs, as `[beach]` is kept only then); `WritePackIni` uncomments a `# key = value` line when the job sets it; `PackDefaults::ini_schema`, staged as `pack-builder/pippin-ini.schema.json`; `DeskHost` `PackSettingsPage*`/`PackSetting*`/`SetPackSetting`/`ResetPackSetting` (`HostPackPage`, `HostPackSetting`); Peregrine `PackBuilderWindow` on tabs (Sources + one per page, generated). Tests: fv_pack +1, DeskKit +6. Mac: all five pages drawn and checked by eye; editing through the window was not driven (background input could not type into it) and is covered by the model and host tests. LX-PB brief extended (settings tabs). | gtest: every key in the template is in the schema and vice versa; mac: every page edits and saves. |
| PB9 | **DONE 2026-12-09.** **Tiles from `.osm.pbf`**: a `.osm.pbf`/`.osm` tiles source runs tilemaker with the tracked Peregrine profile over the AOI (no osmium), then the usual cut; tilemaker from an option, `FV_TILEMAKER` or PATH; Peregrine keeps the path in its user settings. | A pack built from the Kiawah pbf draws the same layers as the cut. |
| PB10 | **DONE 2026-12-09.** **Parity check** (PB-D16): a test that builds each region's tracked `.ppjob` with `fvpackbuild` into a scratch folder, stages the same region with `stage_data.py` into another, and compares them file by file — file set, bytes, and `pippin.ini` by parsed value — listing every difference. It reports and changes nothing; `stage_data.py` and its `REGIONS` tables are not modified. Known differences today: `pippin.ini` region values (wind point, initial search text, style and file names), `peregrine-osm.json`, the debug-only demo ride, hand-edited points, and Charleston's ENC payload (not a builder pack). | Kiawah and Atlanta run and print their difference lists; the tile cut and road graph compare equal (PB1, PB2); a deliberate change to either side shows up in the list. |
| PB11 | **DONE 2026-12-09** (Mac switch, drop and route parity by hand pending) **Mac app from Pippin** (PB-D15): Mac Catalyst build of the Pippin target; packs in a window sidebar; open by File ▸ Open Pack…, drag-and-drop and Finder. | A pack built in Peregrine opens in the Mac app and routes the same as on the phone. |
| PB12a | **DONE 2026-12-09.** `fv_pack_layers.*`: job `layers` clipped by a real geometry–rectangle test into one-table `layers/<stem>.gpkg` files with schema, ids and style kept (default style written where none is stored), `[build]` keys `layers.files`/`layers.hidden`, `ValidatePack` checks them, report rows in `fvpackbuild`; a job without layers builds the same bytes. **Layer core** (PB-D14): pack format and builder. Layers live at `layers/<stem>.gpkg`; `pippin.ini` lists them (`[build]` keys in the schema) with which are off by default; the display name is the GeoPackage's `gpkg_contents.identifier`. Job `layers`: `.gpkg` (each table a layer) or `.geojson` (converted to GeoPackage), with features intersecting the AOI kept whole and the source's style carried over (a GeoJSON gets the default style). `ValidatePack` opens each listed layer. No layers named: the pack is byte-identical to today's. | gtests: a clipped layer holds exactly the intersecting features with schema and style unchanged; GeoJSON in, GeoPackage out; ini keys written and validated; a job without layers builds the same pack as before. |
| PB12b | **DONE 2026-12-09.** `PackBuilderModel` layer sources (add/remove/move/name/on-at-first/table, offers from open feature layers over the area, missing files in `Problems()`), DeskHost accessors, Peregrine Sources ▸ Feature layers, pack session opens layers read-only (fvkit `FeatureOverlay::SetReadOnly`), view-only feature form; a layer's built pack draws in Peregrine (`docs/pb12b-pack-layers.png`). **Desktop**: DeskKit `PackBuilderModel` layer sources (open feature layers offered, as PB3 offers point sources) and `.ppjob` round trip; the Peregrine pack session opens each layer read-only as an `fv.features` overlay; Peregrine Sources tab lists layers; LX-PB brief extended. | gtests: model ↔ job round trip with layers; a pack session opens and closes the layers; mac: a built pack's layer draws in Peregrine. |
| PB12c | **DONE 2026-12-09.** `PPPackLayers.*`: each `layers.files` entry opened as an `fv::FeatureOverlay` in a wrapper that offers no search while hidden, drawn below route and points; switches stored per pack as off/on sets over `layers.hidden`; Layers sheet on iOS, Layers section in the Catalyst sidebar; visible layers searched with the layer name as secondary text; a tapped feature opens a read-only sheet. **Pippin and Osprey**: `PPMap` opens the active pack's layers as read-only feature overlays above the base map and below the user's points; a Layers menu entry (only when the pack has layers) with one switch per layer, remembered per pack; visible layers join search; a tapped feature shows its name and fields read-only. | `fv_pippin_test`: layers listed, visibility per pack, a hidden layer is not searched; simulator: a pack with a cafes layer draws it, toggles it, finds a cafe by name; a pack without layers shows no Layers entry. |
| PB12d | **DONE 2026-12-09.** `port/tools/make_charleston_layer.py` (osmium + ogr2ogr) writes `testdata/layers/charleston-downtown.gpkg`: 555 named places on the peninsula in four kinds, one point table with a rules style; `stage_data.py` stages it for `charleston-enc` only. | Kiawah, Atlanta and Tampa stage byte-identical (old-vs-new `diff -r`); Osprey draws, lists and searches the layer on the simulator. |
| PB13a | **DONE 2026-12-10 (a93354fd).** **Catalog `.osm.pbf`** (PB-D17): the OSM format scans `.osm.pbf` beside `.mbtiles`; coverage from the pbf header bbox (full read fallback); catalog rows carry tile status (missing/stale/current) from the provenance check (PB-D18); a `.mbtiles` with provenance folds into its pbf's row; xxHash64 under `port/`. No tile building yet. | gtests: kiawah/atlanta pbf catalogued with header bounds; a pbf with no bbox gets read bounds; status missing → current after a fixture `.mbtiles` with matching rows; touched pbf with same hash stays current and its mtime row is rewritten; changed bytes → stale; hand-built `.mbtiles` indexed as today; us-south scan time recorded (header only, no hash). |
| PB13b | **DONE 2026-12-10 (298d3a75).** **Background tile builds** (PB-D17, PB-D18): a DeskKit catalog job after the scan builds each missing/stale set with tilemaker (reusing `fv_pack_tilemaker`/`fv_pack_process`), `.partial` then rename, provenance rows written, writable-folder or cache-folder output; progress, cancel; Peregrine catalog dialog shows it. | gtests: kiawah pbf → `.mbtiles` with provenance, catalogued as current; cancel leaves no `.mbtiles`; read-only folder writes to the cache folder; mac: rescan builds Kiawah's tiles and the OSM group draws them. |
| PB13c | **DONE 2026-12-10 (325e3089).** **Profile option** (PB-D19): Map Options setting for the Lua profile (default `process-peregrine.lua`), stored in user settings, passed to tilemaker; changing it asks to regenerate; a recorded `fv_profile` that differs marks the set stale. LX brief in `port/linux-plan.md` extended (catalog tile job, progress/cancel, the option and its dialog). | gtests: option round trip; a profile change marks derived sets stale and leaves hand-built ones alone; mac: changing the option shows the dialog and yes rebuilds. |
| PB13d | **DONE 2026-12-10 (434ff6f3).** **Automatic sources in the builder** (PB-D21): `PackBuilderModel` resolves tiles and graph from the user's catalog (smallest containing pbf), `Problems()` names missing/partial cover and missing/stale tiles, resolved paths saved in the `.ppjob`, hand picks kept in the `.ppjob` and CLI; the dialog's Tiles and Roads rows are replaced by one read-only line naming the chosen pbf and its tile status (PB-D22); `fvpackbuild --catalog`. | gtests: Kiawah AOI picks kiawah.osm.pbf over us-south; AOI past a pbf's edge and AOI across two pbfs are errors; tiles and graph share `fv_source_hash`; a saved job keeps its paths after a rescan; tracked `.ppjob` builds unchanged (PB10 differences list unchanged). |
| PB14a | **DONE 2026-12-10 (8c60ce97).** **Dialog labels and defaults** (PB-D22): rename the style rows; empty style/rules fields show and use the shipped defaults; `PackDefaults` gains `style_light`/`style_dark`, staged by the Peregrine resources phase; write `peregrine-osm-dark.json`; `Problems()` no longer asks for styles; LX-PB brief updated. Independent of PB13. | gtests: a job with no styles or rules builds with the shipped files and its `.ppjob` stores no defaults; mac: a new job shows the three defaults and builds; the dark style draws in a Peregrine pack session. |
| PB14b | **DONE 2026-12-10 (f9b04482).** **Tides from NOAA** (PB-D23): station lookup, fetch and cache in `PackBuilder` (port of `fetch_tides.py`'s hi/lo path), job fields `tides.noaa`/`tides.station`, dialog check box and station line, file row when unchecked; `fvpackbuild --noaa-tides`. | gtests (recorded NOAA responses, no network): nearest station for the Kiawah AOI is 8667062; output equals `fetch_tides.py`'s for the same span; Atlanta AOI is an error naming the nearest station; cached table reused offline; mac: a Kiawah pack built with the box checked shows the beach tide card in Pippin. |
| PB15a | **DONE 2026-12-11 (a3ac125b).** **Pack from Peregrine's state** (PB-D24, PB-D25): one overlay list with roles in `PackBuilderModel` (offers from the overlay stack, at most one Points, default none), DeskHost accessors, Peregrine dialog; styles taken from the OSM styles in use and each layer's current style written into its clipped GeoPackage at build time; the old point/layer source rows go. LX-PB brief updated. | gtests: roles round-trip through the `.ppjob`; a second Points is refused; no Points → empty `.fvpoints` that Pippin opens and adds to; a layer whose style was edited and not saved carries the edited style; the style in use reaches `style.json`; mac: style a layer in Peregrine, build, and the pack draws it the same way in a pack session. |
| PB15b | **DONE 2026-12-11 (4187eded).** **Elevation check box** (PB-D26): model flag replacing the elevation rows, coverage gap from the catalog shown before the build, default from coverage. | gtests: Atlanta AOI over `testdata/lidar` reports full cover; an AOI half off the lidar reports the uncovered share; no elevation → warning and a graph without heights; mac: the box and the warning show in the dialog. |
| PB16a | **DONE 2026-12-12.** **Points schema 4** (PB-D27): `fields` table and `extra` column in `PointOverlay` (read 1–3, save forward), extra fields in `PointOverlay`'s edit/hit API and in search; builder declares unmatched source fields. | gtests: schema 3 file opens and saves as 4 with points unchanged; extras round-trip with types and order; a source with "operating hours" produces that extra field; text extras found by search. |
| PB16b | **DONE 2026-12-12.** **Extra fields in the apps** (PB-D27): Pippin point sheet and editor show and edit extras (iOS, Catalyst); Peregrine point form likewise; LX-PB brief extended. | `fv_pippin_test`: sheet model lists extras in order; simulator: a pack point shows "Operating hours", a new point can fill it in; mac: the Peregrine form edits it. |
| PB17a | **DROPPED 2026-12-13 (PB-D28).** **Scale ranges in Peregrine** (PB-D28): style editor shows rule ranges in scale with zoom, layer range greyed as the limit; drawing already intersects the two. | gtests: effective range = intersection for each rule; mac: a rule outside the layer range shows greyed. |
| PB17b | **DROPPED 2026-12-13 (PB-D28).** **Scale ranges in packs** (PB-D28): builder folds layer ranges into rule zooms at the AOI latitude; `[build]` key for the OSM display-scale factor in the schema and template; Pippin draws tiles with it. | gtests: a layer hidden below 1:25,000 gives every rule the matching `minzoom` at Kiawah's latitude; no layer range leaves rules unchanged; a pack with factor 2.0 picks the same tile zoom in Pippin as Peregrine at the same scale (shared zoom-for-scale function); Kiawah/Atlanta stage byte-identical (PB-D16). |
| PB18 | **DONE 2026-12-11 (a5882e6a).** **Reload the OSM style** (PB-D29): action property kind (additive, fvkit app properties + DeskKit Map Options + Peregrine options window), OSM page Reload beside Style sheet, the vector map re-parses the style from the same path (a reload generation, not a path change), parse failure keeps the old style; LX brief line. | gtests: a style file rewritten on disk at the same path draws its new colour after Reload and not before; a broken file keeps the previous style and returns the error; mac: edit `style.json` in a text editor, Reload, the map changes. |

PB1 and PB2 are independent. PB3 needs PB1. PB4b needs PB1 and the manifest only. PB6 needs only
PB-D5 and can run beside PB1–PB4. PB11 needs PB6–PB7. PB12b and PB12c need PB12a and are
independent of each other; PB12d needs PB12c. PB13a–d run in order; PB13c needs only PB13b's
job and may run beside PB13d. PB14a and PB14b are independent of PB13 and of each other. PB15a needs PB14a (it replaces PB14a's style defaults with the styles in use); PB15b is independent. PB16b needs PB16a; PB16a needs PB15a's Points role. PB17a and PB17b are dropped (PB-D28). PB18 is independent of every other step.
The first usable version (editor, sources dialog, elevation, open the pack in Peregrine) is
PB1–PB4b.

### PB1 as built (2026-12-08)

- `port/PackBuilder/` → `fv_pack` (links `fv_fvkit`; `fv_json`, `fv_zlib` private) and host tool
  `fvpackbuild build JOB --out DIR [--zip] | validate DIR [--no-hash] | zip DIR OUT`. Defaults for
  what a job leaves unnamed (template, rules, DejaVu + licence, maki palette dir) are repo paths
  compiled into the CLI; an app passes its own `PackDefaults`.
- Pack file names: `<stem>.mbtiles/.fvroad/.fvpoints` (stem from the job name), `style.json`,
  `style-dark.json`, `symbols/<sheet>`, `route-weights.json`, `fonts/…`, `tides.json`,
  `pippin.ini`, `pack.json`. Built in `<out>.partial`, validated, then moved; an existing `<out>` is
  replaced only if it holds `pack.json` or is empty.
- Points: `.fvpoints` sources go through `PointOverlay` (no second copy of the schema); feature
  layers read whole (`All`, not `Query`) so a MultiPoint straddling the edge keeps only its inside
  parts. Shape is circle or square from the layer style, size fixed at 18 px. A point wears the
  palette icon its `icon` (else `category`) value names.
- Zip: deflate, pack.json first, no zip64 (a pack over 4 GiB is refused); read back by `Enc`'s
  `ZipReader`.
- Tracked job `port/apps/Pippin/packs/kiawah.ppjob`. Built from `us-south.mbtiles` in 0.7 s: 119
  tiles z0–14, identical tile bytes and metadata to `mbtiles_cut.py` over the same box (the
  `testdata/OSM/kiawah.mbtiles` in today's pack differs: `build_region.py` tiles it with tilemaker).
  Points come from `Data/kiawah.fvpoints`, the hand-edited set, until it moves somewhere tracked.
- Simulator: the pack copied over the installed bundle's `Data/` ran in Pippin
  (`port/apps/Pippin/docs/pb1-kiawah-pack.png`, dark style and sprite, points, tiles).
- Tests: `fv_pack_test`, 23 (job 4, cut 4, points 4, manifest/files/zip 7, build 4).

### PB2 as built (2026-12-08)

- Routing: `RoadGraphBuildOptions::clip` / `clip_box` keep ways with any node in the box, whole
  (osmium `complete_ways`), via a node pass before the way pass; beach polygons and coastlines
  clip the same way. `keep_going` is polled between input blocks and returns `kInterrupted`.
  Stats `clip_nodes_inside`, `ways_clipped`. `fvgraph build --clip W,S,E,N`. Restriction and
  bike-route relations are still read file-wide; ones outside the box count as unresolved.
- `fv_pack_graph.*` → `BuildPackGraph(spec, out, report, progress)`; `fv_pack` now links
  `fv_routing`. Elevation folders are opened as lidar if they hold GeoTIFF DEMs, else DTED.
  Layers are composed at the `ElevationSampler` level, not with fvkit's `ElevationStack`, because
  DTED goes through `GroundSampler` (11/5 posts, `fvgraph`'s defaults) and lidar is read raw:
  lidar first, then DTED, job order within a kind; first finite answer wins. Sample step is the
  finest source's post spacing. Coverage is a 64×64 grid over the AOI, per source and overall.
- Job: `graph.source` is one `.fvroad` (copied; loaded to read whether it has heights) or one or
  more `.osm.pbf`/`.osm` (built); `graph.elevation` lists DEM folders. `pack.json` `elevation`
  is set from the graph. Mixing `.fvroad` with OSM is refused.
- Tracked jobs: `kiawah.ppjob` now builds from `testdata/OSM/kiawah.osm.pbf` (beach, no DEM);
  new `atlanta.ppjob` (lidar + DTED, city rules, Atlanta Streets).
- Proof. us-south (4.1 GB) clipped to the Kiawah box: 3725 nodes / 8638 arcs, identical to
  `build_region.py`'s graph; 151 s, 24 MB peak RSS (three passes, M-series laptop). Atlanta pack
  graph identical to the staged `fvgraph --dem testdata/lidar` graph (310921 nodes, 813564 arcs,
  225–520 m, 298.9 km climbed); 2.7 s, whole pack 3.6 s. Kiawah pack 0.6 s.
- Tests: `fv_pack_test` 28 (+5: graph 3, job 1, build 1), `fv_routing_test` +3 (clip fixture,
  cancel, Kiawah self-clip). The lidar-over-DTED test writes a flat 1000 m lidar tile over the
  west half of a downtown box with `fvkit/test/dem_fixture.h`.

### PB3 as built (2026-12-08)

- `DeskKit/fv_desk_pack_builder.*`; `fv_deskkit` links `fv_pack` publicly (`fv_desk_desk.h`
  holds a `pack::PackDefaults`). `PackBuilderModel` (UI thread): the job edited whole (`SetJob`)
  or by area (`SetBounds`, inverted boxes put in order), `Open`/`Save` of a `.ppjob` with
  `job_path` and `dirty`, `Problems()` (name, area, tile source present, road source present,
  both styles, zoom order), `EstimatedTiles()` (tiles covering the area over the job's zooms,
  z0–14 when unset), listeners, `StartBuild(out_dir, zip)` → `PackBuildJob`.
- Offers. Points: `OpenPointSources(stack)` lists open `fv.features` layers from
  `.gpkg`/`.geojson` and `fv.points` from `.fvpoints`, top-down, unticked; ticking adds a
  `PointSource` (path + table). Elevation: `CatalogElevation(catalog, area)` lists `dted` and
  `lidar` data sources with coverage over the area, lidar first; each is added to the job unless
  the user turned it off (remembered across area changes, cleared by `Open`).
- `PackBuildJob`: `BuildPack` on its own thread; `Progress()` (fraction, step, finished),
  `Cancel()` (next progress report returns false; the partial pack is removed), `result()`,
  `report()`, `Summary()`. Builder string "Peregrine pack builder 1".
- AOI editor: hidden static type `peregrine.pack_aoi` (display order 1000, not user
  controllable) whose factory binds `AoiOverlay` to the desk's model; `AoiEditor` is a stateless
  `OverlayEditor`. The overlay keeps the main view's projection from `OnDraw` (insets ignored),
  draws the box densified 16 steps per edge with 8 handles while focused, and takes mouse input
  only with edit focus: outside = draw, corner/edge handle (±6 px, corners first) = resize the
  sides it names, inside = move by the geo delta. Mouse capture for the drag; Escape restores
  the box; a click without a drag leaves it. Edit hints "Draw/Resize/Move the pack area".
- Desk: `SetPackDefaults`, `PackBuilder()` (made on first use, kept; refreshes point offers each
  call; a model change invalidates while the area overlay is open), `EditPackArea(on)` (enters
  the mode, which creates the overlay; off leaves it and removes the overlay),
  `EditingPackArea()`. Command `tools.pack_builder` "Build Pippin Pack…" under Tools after
  Overlay Manager, enabled by `DeskShell::ProvidesPackBuilder()`; runs
  `ShowPackBuilder(model)`. `FakeDeskShell` records the model. DeskHost bridging is PB4.
- Not done: the graph size estimate (needs a node count per area from the pbf; the tile count
  is shown alone); `CatalogElevation` is tested only through an injected finder (no lidar or
  DTED catalog fixture in testdata).
- Tests: `fv_deskkit_test` +10 (`PackBuilderModel` 4, `PackBuildJob` 1, `AoiEditorTest` 4,
  `PackBuilderTool` 1). `PackBuilder/CMakeLists.txt` exports `FV_PACK_REPO_DEFAULTS` to the
  parent scope for them.

### PB4 as built (2026-12-08)

- `DeskHost` pack builder surface (`fv_desk_host.h`, "Pack builder"): `EnablePackBuilder(dir)`
  ("" = `<app data>/pack-builder`: pippin.ini, route-weights.json, fonts/DejaVuSans.ttf +
  LICENSE_DEJAVU, optional maki/), `TakePackBuilderRequest`, text fields by `HostPackField`
  (name, tiles, first road source, light/dark style, rules, tides, min/max zoom; "" zoom =
  unset), `PackBeach`, bounds, point and elevation rows (`HostPackSource`), `PackProblems`,
  `PackEstimatedTiles`, Open/Save job, `EditPackArea`, build start/progress/cancel/summary/output,
  `ClosePackBuilder`. `HostTick.pack_builder_requested` / `pack_builder_changed` (model
  generation moved, or a build running or just finished). Bounds changes take the stack lock
  (the area overlay draws on the render worker). Setting the road field replaces the job's
  road list with that one file.
- Model additions: `PointRows`/`ElevationRows` (offers, then job sources not on offer),
  `SetPointRowUsed`/`SetElevationRowUsed` (turning off a job-only row removes it),
  `AddPointSource`, `AddElevation`, `generation()`. `SetPointOffers` with an unchanged list is a
  no-op; `Desk::RefreshPackOffers()` runs from the command and every host tick.
- Peregrine: `PackBuilderWindow.swift` — name, W/S/E/N + Draw on Map (toggle) + tile estimate,
  path rows with Choose… (Clear on the optional rules and tides), Beach arcs, zooms, Points and
  Elevation checklists with Add File…/Add Folder…, problems or last summary, Open Job…/Save
  Job…, progress + step + Cancel Build, Show in Finder, "Also make a .pippinpack", Build…
  (save panel names the output folder). Window title follows the job file and its edited state;
  closing leaves area editing. The resources build phase stages `Resources/pack-builder/`
  (maki only when testdata is present).
- Mac by hand (2026-12-08): Tools ▸ Build Pippin Pack… opens; Open Job… on `kiawah.ppjob`
  fills every field, 119 tiles, kiawah.fvpoints, and the catalogued DTED offered ticked;
  Draw on Map: a drag drew the box, inside-drag moved it, the west handle resized only the
  west edge, status bar hints shown. Fixed then: a focused field kept the previous job's text
  (Open Job and Draw on Map now end editing first). Not yet done by hand: Build… through the
  save panel, progress, Show in Finder, and the result in Pippin; the same job built by
  `fvpackbuild` validates (119 tiles, 3725/8638, 15 points, 0.7 s).
- Tests: `fv_deskkit_test` +4 `HostPackBuilder` (tool gating and request, fields/bounds/rows,
  save/reopen/build with zip through the host, a pointer drag drawing the area and panning once
  closed).

## PB4b as built

- `DeskKit/fv_desk_pack_session.*`: `ReadPack(path, scratch, out)` takes a pack folder, its
  `pack.json` or a `.pippinpack` (extracted under the session's scratch dir with `Enc`'s
  `ZipReader`), runs `ValidatePack` without hashes, and resolves `pippin.ini`'s tiles, styles,
  graph, rules and points to absolute paths; home view from `pippin.home_bounds`, else the
  manifest bounds. `MakePackScratchDir()` under the system temp dir.
- `Desk::OpenPack`/`ClosePack`/`open_pack`/`SetDarkAppearance`. The session's catalog is a file
  in the scratch dir (the render worker opens catalogs by path) holding the pack folder as one
  `osm` data source; it replaces the user's catalog and the OpenStreetMap group is selected.
  `osm.style` (light or dark), `routing.graph` and `routing.rules` are set in the in-memory
  settings; `settings.Erase` (new, additive in fvkit) restores a key that was absent. Points
  open through `OverlaySession::OpenFile`; the view zooms to the home bounds. Close closes the
  points overlay if still open, then restores settings, map group, catalog and camera, and
  removes the scratch dir. A failed open changes nothing. The user's catalog elevation is not
  available during a session (the pack's graph carries its own heights).
- Commands `file.open_pack` ("Open Pippin Pack…", enabled by `DeskShell::ProvidesPackSession`,
  asks `ChoosePackToOpen`) and `file.close_pack` ("Close Pippin Pack"), in the File menu after
  the workspace items.
- `DeskHost`: `EnablePackSession`, `TakeOpenPackRequest`, `OpenPack`, `ClosePack`,
  `PackSessionName`, `SetDarkAppearance`; `HostTick::open_pack_requested` and
  `pack_session_changed` (seen by Tick from the open pack's directory, so the menu's Close
  counts too).
- Peregrine: File ▸ Open Pippin Pack… (open panel taking folders, pack.json, .pippinpack);
  the window subtitle names the open pack; `NSApp.effectiveAppearance` drives
  `SetDarkAppearance`; the builder gains **Build and Open…**, which opens the pack when the
  build succeeds. Opening a `.pippinpack`/`pack.json`/pack folder from Finder or `--open`
  starts a session. Quitting closes the session first, so the remembered camera stays the
  user's.
- Known limit: applying Map ▸ Options during a session writes the session's values into the
  user settings.
- Mac by hand (2026-12-08): `--open kiawah.pippinpack --shot` drew the pack's tiles in the
  kiawah-trails style with its 15 points at the home bounds (1:77,745, "osm kiawah"). Not yet
  done by hand: the Atlanta route-climb comparison with `fvgraph route`, Dark Mode switching.
- Tests: `fv_deskkit_test` +4 `PackSession` (ReadPack on folder/pack.json/zip and refusals;
  open sets catalog, group, style, graph, rules, planner, points, view, dark style; close
  restores settings keys exactly, catalog, group, view and removes the extraction; a failed
  open changes nothing; the command asks the shell), `HostPackBuilder` +1 (open request) and
  the build test extended to Build and Open through the host.

## PB6 as built (2026-12-08)

- `PippinKit/PPPackStore.{h,cpp}` → `pippin::PackStore(root, bundled_dir)`: `Bundled()` (id and
  name from its `pack.json`, else "bundled"; a stage_data.py pack has no manifest), `Installed()`
  (subdirectories of the root with a readable `pack.json` with an id and a `pippin.ini`, by name),
  `Active()` (the id in the root's `active` file, written by temp + rename like ChartStore's
  `current`; a missing or removed pack falls back to the bundled one), `SetActive(id)` (the
  bundled id deletes `active`; an unknown id is refused), `DataDir(pack, documents)`.
  ObjC wrapper `PPPackStore`/`PPPackInfo` in `PPPacks.{h,mm}`; error `PPErrorPackSwitchFailed`.
  `pippin_core` now merges `fv_pack` (manifest reading now; `ValidatePack` for PB7).
- Swift `ActivePack` (shared by Pippin and Osprey): store root
  `Library/Application Support/Packs`, resolved once per launch. `MapModel` and `ViewportProbe`
  open `ActivePack.url`. Debug-only `-PPPack <id>` (or `bundled`) sets the active pack at launch.
- Per-pack data (PB-D10, narrowed): the bundled pack keeps `current.fvrte` and `points.fvpoints`
  at the top of `Documents/`, so a 1.x install's data stays where it is with no migration; an
  installed pack's go under `Documents/Packs/<id>/` (id made a safe path component). Per-pack
  UserDefaults: `routeAdjustments` and `PPLastSearchText` (bare key for the bundled pack,
  `<key>.<id>` otherwise). Recorded rides, reports, the symbol size and AIS settings stay global:
  a ride log belongs to the rider, not the area.
- Pack ids are the manifest's, e.g. `org.peregrine.pack.atlanta`, not the folder name.
- Simulator (2026-12-08): the Atlanta pack from `atlanta.ppjob` copied to
  `Packs/atlanta` and launched with `-PPPack org.peregrine.pack.atlanta` drew Atlanta
  (`port/apps/Pippin/docs/pb6-atlanta-pack.png`) without Kiawah's route, seeding its points into
  `Documents/Packs/org.peregrine.pack.atlanta/`; `-PPPack bundled` returned to Kiawah with its
  route (`current.fvrte` byte-identical). Not done by hand: planning a route over Atlanta and
  seeing it come back after a switch.
- Tests: `fv_pippin_test` +6 `PackStore` (203 total).

## PB7 as built (2026-12-09)

- C++ `pippin::PackStore::Import(zip, out, problems, progress)` and `Remove(id)` in
  `PippinKit/PPPackStore.*`. The pack may sit at the archive root or in one top folder; Finder
  `__MACOSX/` and `.DS_Store` are dropped. Refused with a rider-readable reason when the file is
  not a zip, has no `pack.json`, uses another manifest format (`kUnsupported`), carries the
  bundled pack's id, there is not enough free space, or `ValidatePack` (hashes checked) fails.
  Extracted into a dot-named scratch dir under the store and moved in by rename; a same-id pack
  replaces the installed one; scratch dirs from a killed process are swept; `Installed()` skips
  dot directories. `Remove` renames then deletes and clears `active` if it named that pack; the
  bundled pack cannot be removed. The pack's user data under `Documents/Packs/<id>` is kept, so a
  reimport gets its route and points back.
- ObjC: `-[PPPackStore importPackAtURL:progress:error:]`, `removePackIdentifier:error:`,
  `PPPackProblemsKey`; errors `PPErrorPackImportFailed`=9 / `PPErrorPackRemoveFailed`=10; cancel is
  `NSUserCancelledError`.
- Swift: `org.peregrine.pippinpack` UTI (conforms to `public.zip-archive`) and document type in
  `Pippin/Info.plist` only (Osprey untouched; packs for Osprey stay out of scope). `PackInstaller`
  imports off the main thread, reading the file in place. `MapPacksSheet` from menu ▸ Map Packs
  (Pippin flavor only, `AppFlavor.offersMapPacks`): list, tap to switch, swipe to delete with
  confirm, Import… via the Files picker. A manifest-less bundled pack is shown under the app's
  display name.
- Switching is live, no relaunch: `ActivePack.current` is now mutable and `PackSwitch.generation`
  keys `MapScreen` in `PippinApp`, so a switch builds a new `MapModel` over the new pack. Refused
  while a ride is recording. Re-importing the active pack reopens the map over the new copy.
  Supersedes PB6's "resolved once per launch".
- Tests: `fv_pippin_test` +7 (`PackStoreImport` x6, `PackStoreRemove` x1) = 210.
- Simulator 2026-12-09 (Kiawah build): `atlanta.pippinpack` opened via `simctl openurl` gave
  "Switch to Atlanta?" and Atlanta drew (`docs/pb7-switched-to-atlanta.png`); still Atlanta after
  relaunch; the Map Packs sheet (`docs/pb7-map-packs-sheet.png`) switched back to Kiawah with its
  route; a pack with a changed `style.json` was refused "This pack is damaged: size differs:
  style.json." with nothing left in the store (`docs/pb7-corrupt-pack-refused.png`); delete
  emptied the store. Not done: Import… through the Files picker, AirDrop on a device, deleting
  the active pack.

## PB9 as built (2026-12-09)

- Source kind by extension: `PackJob::TilesFromOsm()` is true for `.pbf`/`.osm`; `.mbtiles`
  takes the PB-D2 cut unchanged. No new job field.
- No osmium (the row's "osmium +" is dropped): tilemaker reads the job's pbf directly with
  `--bbox=W,S,E,N` and `--store`, as `build_region.py`'s `tiles_from_source` step does for
  Kiawah, so one external tool is enough. Invocation: `--input --output --config --process
  --bbox= --store`, all paths absolute.
- `fv_pack_process.*`: `RunProcess` (posix_spawn, stdout and stderr on one pipe, last 12 lines
  kept, cancel polled every 100 ms, SIGTERM then SIGKILL after 2 s). `fv_pack_tilemaker.*`:
  `FindTilemaker` (option, `$FV_TILEMAKER`, PATH; kNotFound names the option and the
  variable), `TilemakerResourcesDir` (option, `$FV_TILEMAKER_DIR`, the binary's directory; the
  cwd, since the config names the coastline and landcover shapefiles by relative path),
  `TilemakerArgs`, `RunTilemaker` (a non-zero exit or signal is kIoError with tilemaker's last
  lines; a binary found on PATH says how to name another). Windows: kUnsupported (GUARD), no
  `fv_compat.h` change.
- `BuildPack`: tilemaker writes `<out>.partial/.tilemaker/tiles.mbtiles` (store beside it),
  which then goes through `CutMbtiles` with the job's zooms, so zoom limits, metadata bounds and
  the tile report are the cut's. The scratch goes with the cut; failure and cancel remove the
  whole `.partial`. Progress: "Building map tiles with tilemaker" (no fraction from tilemaker),
  then "Cutting map tiles".
- Machine settings, not job fields: `PackBuildOptions::tilemaker`/`tilemaker_dir`;
  `PackDefaults::tilemaker_config`/`tilemaker_process` (repo `port/Osm/config-peregrine.json`
  and `process-peregrine.lua`, compiled into the CLI; staged by Peregrine into
  `pack-builder/`). CLI: `--tilemaker PATH`, `--tilemaker-dir DIR`, `--tilemaker-config`,
  `--tilemaker-process`.
- DeskKit (additive): `PackBuilderModel::TilesFromOsm`, `EstimateText` (adds "built with
  tilemaker from the .osm.pbf"), `tilemaker()`/`tilemaker_dir()`/`SetTilemaker`/`SetTilemakerDir`
  kept in user settings `pack_builder.tilemaker`/`pack_builder.tilemaker_dir`
  (`SetUserSettings`, wired by `Desk`), passed to every build; `Problems()` lists a tilemaker
  that cannot be found. DeskHost: `PackEstimateText`, `PackTilesFromOsm`,
  `PackTilemaker`/`SetPackTilemaker`, `PackTilemakerDir`/`SetPackTilemakerDir`. Peregrine
  Sources tab: Tiles accepts `.mbtiles`/`.pbf`/`.osm`; tilemaker and Resources rows appear
  while the source is a pbf. Compiled; not driven by hand. LX-PB brief extended.
- Tests: `fv_pack_test` +10 (`PackTilemaker` x8 with a shell-script fake: arguments, cwd,
  zooms and bounds after the cut, resources-dir fallbacks, option/env/PATH order, missing
  binary, exit 3 with its lines, cancel of a sleeping fake leaving no `.partial`, `.mbtiles`
  still cut; `PackProcess` x1; `PackTilemakerKiawah` x1, real); DeskKit +3 (model accepts a pbf,
  settings reach the build, host settings survive the user-settings file).
- Kiawah, real tilemaker (`~/Documents/Source/tilemaker`), AOI from `kiawah.ppjob`: 1.4 s,
  119 tiles z0–14, the same tile set and zoom range as the cut of the shipping
  `kiawah.mbtiles`; 27 of 119 tiles byte-identical. Layers equal except **`park`**, present
  only in the shipping tiles: those were built from the full us-south extract, while
  `testdata/OSM/kiawah.osm.pbf` holds no `leisure=nature_reserve` or
  `boundary=national_park` objects. The test accepts that one gap and says why; the profile
  is unchanged. `fvpackbuild` on a copy of `kiawah.ppjob` with the pbf as tiles source built a
  valid pack (14 files, zip) in 1.3 s; with PATH only it found the broken Homebrew tilemaker
  and failed with its dyld message and the hint.

## PB10 as built (2026-12-09)

- `port/tools/pack_parity.py`, report-only. Per region (kiawah, atlanta) builds `packs/<region>.ppjob`
  with `fvpackbuild` into a scratch folder and runs `stage_data.py --release` into another (seeded
  with `Data/<region>.fvpoints`, since stage_data keeps an existing point set), then lists files on
  one side only, files paired by `pippin.ini` path-key role whose names differ, and content diffs.
  `pippin.ini` compares by parsed value (numeric lists as numbers), SQLite by table contents
  (`.mbtiles` via metadata + tiles; `.fvpoints` ignores row ids and resolves symbol_id to icon
  name), JSON by value, else bytes. `--compare A B` compares two existing folders. Exit 0 when both
  packs are made, 2 on build failure. Writes nothing outside scratch; `stage_data.py` and `REGIONS`
  untouched (PB-D16).
- Tests: `port/PackBuilder/test/pack_parity_test.py`, 9 unittest cases on synthetic packs (ini value,
  extra file, role rename, tile/metadata, renumbered points = numbering only, changed point, JSON
  same value, binary). ctest `pack_parity_compare` (with Python3) and `pack_parity_report` (when
  us-south.mbtiles and kiawah/atlanta `.fvroad` are in testdata); 3554/3554 green.
- First run findings:
  - Road graphs compare equal for Kiawah and Atlanta (Atlanta with lidar + DTED).
  - Tiles differ for both. Shipping `testdata/OSM/kiawah.mbtiles` (2026-12-06) and `atlanta.mbtiles`
    are tilemaker builds (metadata name "Tilemaker to OpenMapTiles schema"), not us-south cuts:
    Kiawah 112 of 119 tiles differ, Atlanta all 424; metadata name, center zoom (14 vs 7) and json
    differ too. The "tile cut compares equal" acceptance line does not hold against today's
    shipping tiles; closing it needs PB9 (tiles from .osm.pbf) or a job pointing at the tilemaker output.
  - Points: Kiawah same places and palette, ids numbered differently; Atlanta same contents, bytes differ.
  - Style/rules file names differ (builder `style.json`/`style-dark.json`/`route-weights.json` vs
    `kiawah-trails*.json`, `atlanta-streets*.json`, `route-weights-city.json`); paired contents equal.
  - Builder only: `pack.json`. stage_data only: `peregrine-osm.json`, CyclOSM `style.json`; the
    Atlanta pack also carries Kiawah's unused styles, kiawah-dark sprites and default
    `route-weights.json` (COMMON rows).
  - `pippin.ini`: wind.lat/lon (builder AOI centre 32.6100/-80.0700 vs 32.6062/-80.0645),
    `movingmap.demo_track` only in stage_data (Kiawah), style/rules file names. `home_bounds` equal by value.

## PB11 as built (2026-12-09)

- Core: `catalyst` configure and build presets in `CMakePresets.json`, binaryDir `build-catalyst`.
  CMake has no Catalyst system, so it is `CMAKE_SYSTEM_NAME=iOS` (FVW_IOS on: no tests, CLI tools
  or pyfvw) against the `macosx` SDK, with `-target arm64-apple-ios17.0-macabi` in
  `CMAKE_C_FLAGS`/`CMAKE_CXX_FLAGS` and `CMAKE_OSX_DEPLOYMENT_TARGET` unset, so no
  `-mios-version-min` contradicts the triple. arm64 only. `libpippin_core.a` objects carry
  `LC_BUILD_VERSION` platform 6 (Mac Catalyst), minos 17.0.
- Xcode project: `SUPPORTS_MACCATALYST = YES` on Pippin and PippinKit (Osprey and the extensions
  unchanged); Pippin is "Optimize for Mac" (`TARGETED_DEVICE_FAMILY[sdk=macosx*] = 2,6`,
  `SUPPORTS_MAC_DESIGNED_FOR_IPHONE_IPAD = NO`). PippinKit's `LIBRARY_SEARCH_PATHS[sdk=macosx*]`
  points at `build-catalyst`, and the core check phase maps `macosx` to the `catalyst` preset.
  The PippinShare and PippinActivity embeds and target dependencies have `platformFilter = ios`.
  Mac signing: `CODE_SIGN_IDENTITY[sdk=macosx*] = "-"` for local runs,
  `CODE_SIGN_ENTITLEMENTS[sdk=macosx*] = Pippin/PippinMac.entitlements` (location only) and
  `ENABLE_HARDENED_RUNTIME[sdk=macosx*] = YES`. The iOS time-sensitive notification entitlement
  needs a provisioning profile and is left off on the Mac. Not sandboxed (Chris, 2026-12-09): the
  Mac app is a GitHub download for developers testing packs, not a Mac App Store app, and they
  want their own files. `DocumentFolder.documents/support/caches` add a `Pippin` subfolder on
  the Mac, so app data goes to `~/Documents/Pippin`, `~/Library/Application Support/Pippin`
  (packs, charts) and `~/Library/Caches/Pippin`. Release by Developer ID + notarization, recipe
  in BUILDING.md "A GitHub release of the Mac app". `fv_pack_process.cpp` returns kUnsupported
  on iOS and Catalyst (no posix_spawn there), since `pippin_core` merges `fv_pack`.
  iOS settings, `ExportOptions*.plist` and bundle ids are unchanged.
- Gated on Catalyst: ActivityKit is unavailable there, so `RideActivityAttributes` compiles out
  and `RideActivity` is a no-op class with the same methods; no other source needed a guard.
  Nothing rider-visible changes on iOS.
- Window: `MacWindow.swift` (Pippin target only, `#if targetEnvironment(macCatalyst)`), a
  `NavigationSplitView` with `MapPacksList` in the sidebar and `MapScreen` in the detail pane,
  default 1280 x 860, minimum 820 x 560. `MapPacksSheet` was split into the sheet chrome and
  `MapPacksList`, which both use; the list reloads on `PackSwitch.generation` and on the Mac
  leaves the install outcome to the map screen's "Switch to …?" and refusal alerts
  (`reportsOutcome: false`); right click offers Delete Pack… on the Mac. The sidebar switches by
  setting `PackSwitch.requested`, which `MapScreen` takes through its own `switchPack` (refused
  while recording). `MapScreen` ignores the safe area to fill a phone, which on the Mac put the map
  and its controls under the sidebar; the detail hosts it in a `UIHostingController` with
  `safeAreaRegions = []`, so it gets the pane's frame and `MapScreen` is unchanged.
- Opening packs: File ▸ Open Pack… (⌘O, `PackCommands`, after New Window) and the sidebar's +
  show a `.fileImporter`; `.onDrop(of: .fileURL)` hands the first dropped file to
  `PackInstaller.install`, which refuses a non-pack with its reason; Finder opens arrive at
  `MapScreen.onOpenURL` through the existing document type. No new import logic.
- Mac by hand (2026-12-09, macOS 27 / Xcode 27): Kiawah with the sidebar
  (`docs/pb11-kiawah-sidebar.png`); `atlanta.pippinpack` from `fvpackbuild ... --zip` opened with
  `open -a Pippin.app` (the Finder path) listed Atlanta in the sidebar and offered "Switch to
  Atlanta?" (`docs/pb11-open-switch-offer.png`); relaunched with `-PPPack
  org.peregrine.pack.atlanta`, Atlanta drew with its sidebar row checked (`docs/pb11-atlanta.png`).
  Not done: the Switch button, the sidebar switch, ⌘O, drag-and-drop, and planning a route on
  the Mac. Input to the window was not driven, so routing parity on the Mac is unchecked. The
  reference for that check, `fvgraph route` over the Atlanta pack's graph and rules from downtown
  (33.7537, -84.3863) to Decatur square (33.7748, -84.2963): 9.84 km, climb 95 m, descent 90 m.
- Known: the "Switch to …?" alert's message still says "Map Packs in the menu"; on the Mac the
  packs are in the sidebar.

## PB12a as built (2026-12-09)

- Job: `PackJob::layers`, each `LayerSource{path, table, name, visible}`; `.ppjob`
  `"layers": [{"path", "table", "name", "visible"}]`, defaults omitted on write (`visible`
  written only as `false`), relative paths resolved like the rest, a job without the key reads
  as empty. `SafeFileStem(name, fallback)` is the stem rule `PackJob::FileStem` now calls.
- `fv_pack_layers.*` → `BuildLayers(sources, bounds, pack_dir, report)`. A `.gpkg` gives one
  layer per feature table (or the one `table` names); a `.geojson`/`.json` gives one. Display
  name: the job's `name`, else `gpkg_contents.identifier` (the table name when there is none),
  else the GeoJSON layer name (its `name` member, else the file stem). The output is
  `layers/<stem>.gpkg`, stem from the display name, `-2`, `-3` … when taken. A GeoPackage keeps
  its table name and description; a GeoJSON table is the stem with `_` for `-` (`layer_`
  prefixed when it starts with a digit, `gpkg` or `rtree`). Schema (types, titles, bounds, all
  `gpkg_data_columns` metadata) and feature ids are kept; Z/M only when every kept geometry has
  them, as `GeoPackage::WriteLayer` decides. SRS: `OpenLayer` reads WGS-84 only and refuses the
  rest, which fails the build naming the file and table.
- Clip: `Query(box)` (R-tree or envelopes) as the fast reject, then
  `GeometryIntersectsRect`: points inside, edges inclusive; lines when a segment meets the box
  (Liang–Barsky, so crossing with both ends outside counts and passing a corner does not); areas
  when the exterior ring meets the box, else when the ring holds the box's south-west corner
  (even-odd cast), holes ignored; multi-geometries and collections when any part does; null and
  empty dropped. Plane lon/lat; an AOI never crosses ±180. `dropped` = source count − kept, so it
  counts outside and null together. A layer with nothing kept is still written.
- Style: the `fv_style` JSON from `ReadLayerStyle` is written back with `WriteLayerStyle`, byte
  for byte; a GeoJSON's own `fv_style` member counts as its stored style. No stored style:
  `WriteFeatureStyleJson(FeatureStyle{})`, what `FeatureOverlay` draws with when none is stored.
  QGIS's own `layer_styles` columns (`styleQML`, `styleSLD`) are not copied.
- `pippin.ini`: new optional `[layers]` section between `[guidance]` and `[tides]`, keys
  `files` and `hidden` commented out, `[build]` tier, type `string`, in the schema. Written as
  `files = "layers/a.gpkg, layers/b.gpkg"` in job order and `hidden = "…"` only when some layer
  starts off. With no layers the builder drops the whole section, so its `pippin.ini` is
  byte-identical to the template without it. stage_data.py copies the template, so the staged
  Kiawah `pippin.ini` gains the commented section: `fv::Settings` reads the old and new template
  as the same 63 keys and values, no warnings.
- `ValidatePack` → `CheckPackLayers`: each `layers.files` path exists and opens as a GeoPackage
  with exactly one feature table; `layers.hidden` names only listed files. The manifest already
  lists files recursively, so layer files are hashed like the rest.
- `PackReport::layers` (name, file, source, visible, kept, dropped, style carried);
  `fvpackbuild` prints `layer   Name -> layers/x.gpkg: K kept, D dropped, own|default style[, off
  at first]`. The Kiawah job plus `testdata/point_line_area.gpkg` and `testfeatures.gpkg`
  builds and validates: Rivers 3, Restaurants 5, golf 0 kept (all with their own styles);
  `testfeatures` named "Far Away" and off, 0 kept, 5 dropped.
- Tests: `fv_pack_test` 54 (+8). `PackLayers` 6 (rect test per type, clip with schema/values/
  style unchanged and two tables to two files, table filter and shared names, GeoJSON typed as
  read, `CheckPackLayers` refusals, job round trip and old job); `PackBuild` +2 (layers listed,
  hidden, hashed, validated, a removed file refused; a no-layers job builds the same bytes as a
  build from the template without `[layers]`). Fixture GeoPackage written by the test
  (`test::WriteLayerFixture`). `pack_parity_report` passes with the PB10 difference list unchanged.

## PB12b as built (2026-12-09)

- `PackBuilderModel` layer sources over `PackJob::layers`: `AddLayerSource(path, table)` (the
  same path and table again is ignored; a file may also be a point source), `RemoveLayerSource`,
  `MoveLayerSource(from, to)`, `SetLayerName`, `SetLayerVisible`, `SetLayerTable`. They
  round-trip through the `.ppjob` via `PackJob`. `Problems()` adds "Layer file not found: …".
- Offers: `OpenLayerSources(overlays, bounds)` lists open `fv.features` layers read from a
  `.gpkg`/`.geojson`/`.json` (not feature-source layers) whose layer extent meets the area,
  top-down, one per table; none without a valid area. `SetLayerOffers` (same list = no-op),
  `layer_offers()`, `UseLayerOffer(i, on)` adds `{path, table}` on at first.
  `Desk::RefreshPackOffers` sets both point and layer offers, with the model's current bounds,
  on the command and every host tick.
- `DeskHost`: `HostPackLayer` (path, table, name, label, visible); `PackLayerCount`/`PackLayerAt`,
  `AddPackLayerFile`, `RemovePackLayer`, `MovePackLayer`, `SetPackLayerName`,
  `SetPackLayerVisible`, `SetPackLayerTable`, `PackLayerOfferCount`/`PackLayerOfferAt`/
  `SetPackLayerOfferUsed`, `PackSessionProblems`, `FeatureFormViewOnly`.
- Pack session: `PackContents::layers` (`PackLayer{path, visible}` in `layers.files` order,
  `visible` false for `layers.hidden`) and `problems`. `ReadPack` treats a `ValidatePack`
  problem that names a listed layer file (missing, size differs, not a one-table GeoPackage) as
  that layer's: the layer is dropped into `problems` and the rest of the pack opens; any other
  problem still refuses the pack. `Desk::OpenPack` opens each layer through
  `OverlaySession::OpenFile` as `fv.features` before the points (so file order is bottom-up and
  the points stay on top), calls `SetReadOnly(true)` and `SetVisible(visible)`; one that fails
  is closed if half-open, added to the problems and logged (`Warn`). `Desk::pack_problems()`.
  `ClosePack` closes the layers (dirty cleared first: a style change in a session is dropped,
  never saved over the pack) and makes the overlay current again that was current before, so
  the stack and the current overlay are as they were. Peregrine alerts "Some of the pack's
  layers were not opened" with the problems after a successful open; `OpenFile`'s own error
  report for a failing layer also reaches the shell.
- fvkit (additive): `FeatureOverlay::SetReadOnly(bool)`, `read_only()` (also true for a
  feature-source layer), `kReadOnlyLayerHint` "Read-only layer". A read-only layer has no edit
  target, takes no mouse or key input, sets `Persistence::is_read_only` (Save becomes Save As)
  and keeps the flag across reopening. Attributes, hit tests, search and drawing are unchanged.
- Feature form: `FeatureFormModel::SetViewOnly`/`view_only()` refuse `SetText`, `SetEndText`
  and `Apply` (kUnsupported). `Desk::EditFeature` opens a read-only layer's form view-only,
  titled "Feature — …". `overlay.fields` is disabled for a read-only layer. Peregrine's
  feature form shows values as text (phone/URL/email keep their button beside a non-editable
  field), hides Revert/Cancel/Apply and labels OK "Close". Layer Style, Style This Feature and
  Layers ▸ Source ▸ New Layer… are not blocked.
- Peregrine Sources tab: "Feature layers" below Points/Elevation — rows with a name field
  (placeholder "Name from the file"), file label, On at first, up/down (SF Symbols chevrons),
  remove; **Add…** (`.gpkg`/`.geojson`/`.json`); beside it the "Open layers over the area"
  check list. The lists use buttons, not drag, as the point lists do. Estimate line unchanged.
  LX-PB brief extended (`port/linux-plan.md`).
- Mac (2026-12-09): `peregrine_core` and Peregrine (Debug) build. A Kiawah job with
  `testdata/point_line_area.gpkg` and `testfeatures.gpkg` ("Far Away", off) built with
  `fvpackbuild`; `Peregrine --open <pack> --shot` drew Rivers and Restaurants over the pack's
  tiles at the home bounds (`port/apps/Peregrine/docs/pb12b-pack-layers.png`). Not done by
  hand: the Feature layers section of the builder window, the view-only form, toggling a
  hidden layer on, Close Pippin Pack in the running app.
- Tests: `fv_deskkit_test` 437 (+4): `PackBuilderModel.LayerSourcesRoundTripThroughAPpjob`,
  `PackBuilderTool.OffersOpenFeatureLayersOverTheArea`,
  `PackSession.LayersOpenReadOnlyInFileOrderAndClosingRestoresTheStack` (also the view-only
  form and `overlay.fields`), `PackSession.ALayerThatFailsIsSkippedAndNamed` (a layer file
  removed after the build). `fv_fvkit_test` 1600 (+1):
  `FeatureOverlay.AReadOnlyLayerRefusesEditingAndKeepsItsAttributes`. Packs in the tests are
  built with `BuildPack` from `test::WriteLayerFixture`.

## PB12c as built (2026-12-09)

- `PippinKit/PPPackLayers.*` (C++): `pippin::PackLayers::Open(pack_root, settings)` splits
  `layers.files` and `layers.hidden` with `fv::pack::SplitLayerList` and opens each file as an
  `fv::FeatureOverlay` (`FileOpen`, stored style). A file that is missing or fails to open is
  skipped with `FV_LOG_WARNING("pack layer … skipped: …")`; the rest still open. Each layer is
  wrapped in `pippin::PackLayerOverlay`, which draws and searches through the feature overlay,
  is named from `layer()->Name()` (`gpkg_contents.identifier`), and returns null from
  `AsSearch()` while hidden. `fv::app::SearchSession` walks every overlay whatever its
  visibility, so this is what keeps a hidden layer out of search. The wrapper has no hit test,
  snap or edit target: route snapping, point editing and picking are unchanged.
- `PPMap` adds the layers to its overlay manager before the route and points overlays, so they
  draw above the base map, ENC and base labels and below route, points and ownship, in file
  order. `drawOverlayIfStale` passes the band's display scale to every layer. Search rows from a
  layer are `kPoi` with `detail` = layer name (new `PPSearchResult.detail`, additive);
  duplicate rows are dropped with `fv::app::SearchRowsAreDuplicates` as before. New API
  (additive): `PPMapLayer` (file, name, visible), `layers`, `applyLayerChoicesOff:on:`,
  `setLayerFile:visible:`, `layerFeatureNear:inViewport:tolerance:` → `PPLayerFeature`
  (title, layer name, coordinate, field names/values/action URLs). A tap is converted through
  the ground into band pixels like `chartFeaturesNear`; tolerance is
  `points.feature_hit_tolerance`. Fields: `FormatFieldValue`, empty values skipped,
  `FieldActionUrl` with the role guessed from the field name when the layer sets none (phone,
  tel, telephone → phone; email; url, website, web, link, homepage → URL).
- Visibility: `ActivePack.key("PPLayersOff")` and `ActivePack.key("PPLayersOn")` (bare key for
  the bundled pack, `<key>.<id>` otherwise) hold string arrays of layer files the user turned
  off and on. A file in neither set follows `layers.hidden`, so a pack update that changes the
  default still applies to untouched layers. `MapLayerState.shared` (Swift, main actor) holds
  the current pack's switches for the map screen sheet and the Mac sidebar; `MapModel` attaches
  it when it opens a pack, so switching packs loads that pack's state.
- UI (`Pippin/MapLayers.swift`): map menu **Layers** (above Map Packs) only when the pack has
  layers, opening `MapLayersSheet` with one switch per layer in file order. Catalyst: the
  sidebar's `MapPacksList` gains a trailing **Layers** section with the same switches, shown
  only when there are layers. A tap tries user points first, then a visible layer feature
  (`LayerFeatureSheet`: Directions To, title, layer name, fields with phone/URL as links,
  coordinate; no edit or delete), then the existing chart/map-info chain. Search rows show
  `detail` as a caption under the title. Data without layers: no layer overlays, no menu entry,
  no sidebar section, `layerFeature(under:)` returns nil at once, so taps and search are as
  before.
- Tests: `fv_pippin_test` 236 (+6, `PackLayers`: listed in ini order with names; stored
  choices override the default only where made; a visible layer is searched and a hidden one is
  not; a missing or broken file is skipped; data without layers lists none; a tap on a visible
  feature gives title, formatted fields and tel:/https action URLs). The packs are built with
  `fv::pack::BuildPack` from a GeoPackage fixture written by the test.
- Simulator (iPhone 17 Pro, Kiawah job plus a five-point "Cafes" GeoJSON, `-PPPack`):
  `docs/pb12c-layer-drawn.png`, `pb12c-menu-with-layers.png`, `pb12c-layers-sheet.png`,
  `pb12c-layer-off.png`, `pb12c-search-layer-off.png`, `pb12c-search-layer-on.png`,
  `pb12c-cafe-callout.png`, `pb12c-bundled-no-layers.png`. The off switch survived closing and
  reopening the sheet. Catalyst and Osprey build; neither was run with a layer pack.
- Known: layer markers draw flat in the tilted view (the overlay image is draped, not
  billboarded); the default style draws points as red dots without labels.

## PB12d as built (2026-12-09)

- `port/tools/make_charleston_layer.py --pbf <extract> --out testdata/layers/charleston-downtown.gpkg`:
  `osmium extract` of the peninsula (-79.965,32.765 to -79.920,32.810) from
  `testdata/OSM/us-south-261129.osm.pbf`, then two `ogr2ogr` SQLite-dialect queries (OSM `points`, and
  `multipolygons` reduced with `ST_PointOnSurface`) appended into one table `charleston_downtown`
  (identifier "Downtown Charleston"). Named places only, first matching kind wins: Food & drink
  (amenity restaurant, cafe, bar, pub, fast_food, ice_cream, biergarten), Lodging (tourism hotel,
  guest_house, hostel, motel), Sights (tourism museum, attraction, gallery, viewpoint; amenity theatre,
  place_of_worship; historic fort, monument, building, church, ship, yes; memorials left out, 236 of
  them), Services (pharmacy, hospital, clinic, fuel, post office, ferry terminal, toilets, bank, ATM,
  library, police, tourist information). Fields: name, kind, type, cuisine, address, phone, website,
  opening_hours. 555 places (326 / 106 / 65 / 58), 232 KB. Rebuilt in about 17 s.
- Style: a rules style in `layer_styles.fv_style`: circles coloured by `kind` (a `match`), and a
  name symbol layer with `minzoom` 16. The first try, a categorised style with labels, piled the names
  into one unreadable block at harbour scale; the generated renderers have no zoom limit, while rules
  go through the MapLibre engine, which has one. Feature titles still come from `name`.
- `stage_data.py`: `CHARLESTON_LAYER` row (`testdata/layers/…` → `layers/charleston-downtown.gpkg`) and
  `CHARLESTON_LAYERS_APPEND`; the Charleston ini drops the template's comment-only `[layers]` section
  and appends one with `files`. Tampa keeps `CHARLESTON_ENC_APPEND` unchanged. testdata is untracked,
  so a fresh checkout runs the tool before staging Charleston.
- Osprey's About sheet adds "Place layers from OpenStreetMap" when the pack has layers (ODbL credit;
  Osprey otherwise credits only NOAA).
- Checked: Kiawah, Atlanta, Tampa staged with the old and new `stage_data.py` are identical
  (`diff -r`); Charleston differs by `layers/` and the `[layers]` lines. Osprey on the iPhone 17 Pro
  simulator: markers by kind, no names at harbour scale (`docs/pb12d-osprey-downtown-layer.png`);
  Layers sheet with one "Downtown Charleston" switch (`pb12d-osprey-layers-sheet.png`); search
  "Millers" finds "Millers All Day", captioned "Downtown Charleston" (`pb12d-osprey-search.png`). Not
  checked by hand: names at zoom 16, the About credit, a tap on a marker.

## PB13 as built (2026-12-10)

- Header bbox: kiawah, atlanta and kiawah2 pbfs have none, so bounds come from one full read (318 ms for
  both); us-south has one, header-only scan 0.5 ms. Kiawah tile build 1.1 s.
- tilemaker picks its output format by extension and cannot write `.partial`: it writes into a hidden
  `.<stem>.tilemaker/` scratch folder, then `.partial`, then rename.
- A hand-built `<stem>.mbtiles` beside a pbf is never overwritten and pushes the derived set into the cache
  folder; `testdata/OSM/kiawah.mbtiles` does this, giving two Kiawah sets in one series, and the OSM group
  draws only the first row of a series.
- Hashing a changed 4 GB pbf is not cancellable.
- A missing row's path is empty when there is no writable place and no cache dir (pyfvw/tests only).
- `RegenerateOsmTiles` is refused in a pack session.
- No UI switches a manual job to catalog mode (the host API exists).
- The PB10 parity report is unchanged.

- *Fixed (2026-12-22):* the resolver took `atlanta.osm.pbf` (cut at -84.25, no header bbox, whole ways out to
  -83.42) for an area reaching -84.11, and the pack's east side was empty. An extract is now preferred when its data
  reaches every edge of the area (`PbfDataBounds`: the header bbox, else the node bounds less 0.1% of nodes per
  side); a short one is used only when nothing better is catalogued, with a warning. Sources kept in a `.ppjob` are
  checked the same way. Catalogued coverage is unchanged, so no rescan is needed. Kiawah's own box ends in open sea,
  which looks short, so it resolves to us-south until `kiawah.osm.pbf` is cut again with `osmium extract
  --set-bounds`, which `build_region.py` and the docs now use. Tiles and roads still come from one extract. The
  Atlanta Sample road graph from us-south takes about 150 s.
- *Atlanta extract re-cut (2026-12-22):* `testdata/OSM/atlanta.osm.pbf` is now the Atlanta Sample box
  (-84.564962,33.613669,-84.110330,33.939148) from us-south-261129, `--set-bounds --strategy=smart`; the sample's
  roads build in 3.4 s with the same graph. Edges compare with 1e-5 degree of slack, since a cut to printed bounds
  differs from the area by rounding. The box no longer holds all of Pippin's Atlanta region (-84.61..-84.25,
  33.67..33.97): `packs/atlanta.ppjob` would lose a strip on the west and north. `build_region.py atlanta` still cuts
  Pippin's box to the same file name.

## PB14 as built (2026-12-10)

- PB14a: `style_light`/`style_dark` default to `osm-styles/peregrine-osm.json` and the new
  `peregrine-osm-dark.json` (`port/tools/make_peregrine_osm_dark_style.py` from `peregrine-osm.json`, Atlanta-dark
  palette). `DeskHost::EnablePackBuilder` takes them from `osm-styles/` beside `pack-builder/`; no xcodeproj change
  (the resources phase already copies `port/Osm/styles`). Empty rows show "Peregrine default (<file>)"
  (`DeskHost::PackFieldDefault`); `fvpackbuild` fills `FV_PACK_STYLE_LIGHT`/`DARK`. fv_pack +1, fv_deskkit +2, fv_osm +1.
- PB14b: `fv_pack_tides` ports `fetch_tides.py`'s hi/lo path over an injected `HttpGet`: station list, nearest
  station to the AOI centre within 25 km (else an error naming the nearest, id and km; an explicit station skips the
  distance check but must exist), current UTC year + 4, padded, one request per year, byte-identical
  `peregrine-tides/1` (Python float repr). Kiawah -> 8667062 at 5.83 km; Atlanta -> error naming Purrysburg
  Landing, S.C. (8668701), 351.4 km. Live: `fvpackbuild` output byte-identical to `fetch_tides.py 8667062 2026-2030`.
- `fv_pack_curl` (libcurl, non-iOS, when `find_package(CURL)` succeeds) is linked by `fvpackbuild` and `fv_deskkit`,
  so `libperegrine_core.dylib` links `/usr/lib/libcurl.4.dylib`. It omits `CURLOPT_ACCEPT_ENCODING` (with it NOAA
  replies failed "Failed writing received data"); web-features' transport still sets it and may hit the same.
- Cache: station list and tables by station and span in `tides/` beside `osm-tiles/` (`fvpackbuild --tide-cache DIR`),
  so rebuilds work offline. The station list never expires (delete the file to refresh). `fetched` is the UTC date
  (Python uses local).
- Job fields `tides_noaa`/`tides_station`, written only when set; `fvpackbuild --noaa-tides [STATION]`; the build sets
  `[tides] file` and `station`; the fetch runs before the tile cut so a bad station fails fast.
- `PackBuilderModel` resolves the station on a worker thread (`TideStationLookup`, polled from `DeskHost::Tick`);
  `Problems()` names a far or unknown station or no transport; a failed request does not block the build. Peregrine:
  "Tides from NOAA" check box, station line and id field, Tide table row when unchecked. New additive host accessors
  `PackTidesNoaa`/`SetPackTidesNoaa`, `PackTideStation`/`SetPackTideStation`, `PackTideStationId`/`Name`/`Text`.
- Tests: recorded NOAA fixtures in `port/PackBuilder/test/noaa/` and ctest `pack_fetch_tides_fixture` (runs
  `fetch_tides.py` through a harness against them); fv_pack +13, fv_deskkit +3. Suite 3659/3659; Peregrine app and
  Catalyst `pippin_core` build.
- Not checked by hand: a new job shows the three defaults and builds; the dark style in a pack session; a Kiawah pack
  built with the box checked shows the beach tide card in Pippin.

## PB15a as built (2026-12-11)

- One "Feature overlays" list with roles (`PackRole` kNotInPack/kLayerOn/kLayerOff/kPoints) replaced the point and
  layer source rows. Removed: `PackBuilderModel` point/layer offers and source setters; `DeskHost` `PackPoint*`,
  `PackLayer*`, `HostPackLayer`. Added: `OpenPackOverlays(overlays, bounds, cache)` (area rule kept; `PointOnlyCache`
  per layer revision); model `SetOverlays`/`RefreshOverlayOffers`/`SetOverlayOffers`/`OverlayRows`/`SetOverlayRole`/
  `StylesText`/`TakeAppState`; `DeskHost` `HostPackRole`, `HostPackOverlay`, `PackOverlayCount`/`PackOverlayAt`/
  `SetPackOverlayRole`/`PackStylesText`.
- Roles map onto existing job fields (`layers[].visible`, `points[]`), so no new `.ppjob` format. Points is offered
  only for an overlay with at least one feature, all Point/MultiPoint, or a `.fvpoints` overlay; a `.fvpoints` cannot
  be a layer. At most one Points via the dialog (several from a job file are kept; CLI merges). None by default gives
  an empty `.fvpoints` (`BuildPoints` already wrote one).
- Snapshot at build and save (`TakeAppState`): each open layer's name and in-memory style (`LayerSource::style_json`,
  never in the `.ppjob`; `BuildLayers` uses it in place of the stored style), so unsaved style edits are included.
  Unsaved feature edits are NOT carried (points and layers read the file on disk). `layers.files` is bottom-first, so
  the snapshot writes `job.layers` bottom-up, entries whose overlay is not open first (below the open ones). Job
  entries not open stay listed "(not open)" with roles of their own kind; Not in pack drops them.
- Map styles: light from `osm.style`, dark from the new Map Options key `osm.style_dark` ("Dark mode style", empty =
  shipped `peregrine-osm-dark.json`; Peregrine draws with it only in a pack session). Shipped or empty leaves the job
  field empty (`PackDefaults`). A missing file is a `Problems()` line and blocked the build until PB15b (moved in PB15b to
  a non-blocking warnings list). The style rows are replaced by a read-only "Map styles" line. Styles are taken only
  when the model has user settings; names and styles only when it has the overlay stack.
- Desk: `RefreshPackOffers` became `RefreshOverlayOffers`; `PackBuilder()` passes the overlay stack.
- LX-PB brief in `linux-plan.md` updated (overlay list, roles, styles line, `osm.style_dark`).
- Tests: fv_pack +1 (`PackLayers.AGivenStyleReplacesTheStoredOne`); fv_deskkit added
  `OverlayRolesRoundTripThroughAPpjob`, `SeveralPointsFromAJobFileAreKept`, `TheStylesInUseReachThePack`,
  `OffersOpenOverlaysOverTheAreaWithTheRolesTheyAllow`, `ABuildTakesTheOpenLayersAsTheyAreDrawn`; replaced
  `LayerSourcesRoundTripThroughAPpjob` and `PointOffersFollowTheJob`; others rewritten. Suite on main 3662/3662
  (2026-12-11); Peregrine Debug builds.
- Not checked by hand: the new dialog in the running app; a GUI-styled layer built into a Kiawah pack and drawn in a
  pack session; the dark style in a pack session. `peregrine.ini.sample` does not yet document `osm.style_dark`.

## PB15b as built (2026-12-11)

- `PackJob::include_elevation` (default true, written to the `.ppjob` only when false). Off builds no heights; the
  elevation folders are kept. No `fvpackbuild` flag: the `.ppjob` key turns it off.
- `CatalogElevationCover`: catalog DTED/lidar over the AOI, lidar first. `covered` is measured on a 64x64 grid of cell
  centres against the coverage rectangles (nodata is not looked at); `lidar`/`dted` flags feed the text.
- The box follows covered > 0 until the user sets it. An opened job keeps its value; NewJob follows again. A new job
  is off until an area with cover is drawn. `RefreshSources()` re-measures.
- Build/save snapshot (`TakeAppState`) takes the cover's sources when on, clears `job.elevation` when off, and leaves
  it alone without a finder.
- Non-blocking `Warnings()`: partial cover "N% of the area has no elevation; heights there are interpolated." (clamped
  1-99), no cover "no effect", and the missing light/dark map style lines moved here from `Problems()` (shipped style
  used).
- Removed: `PackSourceOffer`, `CatalogElevation`, elevation offers/rows/AddElevation, DeskHost `HostPackSource`/
  `PackElevation*`/`AddPackElevationFolder`. Added: DeskHost `PackIncludeElevation`/`SetPackIncludeElevation`/
  `PackElevationText`/`PackWarningCount`/`PackWarningAt`.
- Peregrine: "Include elevation in routes" box, the elevation line, and an orange warnings row that never disables
  Build. LX-PB brief updated.
- Tests: fv_pack +1 (`PackJob.IncludeElevationIsWrittenOnlyWhenOff`; `BuildsTheGraphFromOsm...` extended); fv_deskkit
  +5 (`IncludeElevationFollowsTheCoverUntilSet`, `CatalogElevationCoverMeasuresTheArea`,
  `TheElevationBoxDecidesTheGraphsHeights`, `NoElevationOverTheAreaIsAWarningAndAFlatGraph`,
  `AtlantaLidarCoversTheAtlantaArea`: output_USGS10m.tif spans -84.676...-84.040, 33.591...34.120; atlanta.ppjob AOI
  covered 1.0, -84.24...-83.84 about 50%). Suite on main 3667/3667; Peregrine Debug builds.
- Not checked by hand: the box, the elevation line and the warnings row in the running dialog.

## PB16a as built (2026-12-12)

- `.fvpoints` schema 4: table `fields(key PK, label, type text|number|date|url|phone, ord)` and
  `points.extra TEXT NOT NULL DEFAULT '{}'`, a JSON object keyed by field key. `MigrateColumns` adds `extra`; schema 1-3
  files open with no fields, and saving writes schema_version 4.
- API: `PointFieldType`, `PointField{key,label,type}`, `ToString`/`PointFieldTypeFromString` (unknown -> text),
  `MapPoint::extra` (std::map key -> text), `PointOverlay::fields()/SetFields/AddField` (replaces in place by key)
  `/FindField`. Vector order is display order (`ord` written as the index). Editing goes through the existing whole-row
  `UpdatePoint`/edit session, since MapPoint carries `extra`. Field declarations have no undo.
- JSON: empty values are dropped. A number field's value that parses whole is written as a JSON number (integral ->
  integer), so 1e3 or 042 read back as 1000 or 42. Undeclared keys are kept and saved but shown by nobody. On read,
  numbers and booleans become text.
- Info sheet (`InfoAt`): extras come after URL and before Layer, in field order, labelled by `label`. Search: if the
  label (name, else category) does not match, a text-typed extra is tried; such a hit gets quality 2 and the detail
  line "· Label: value". url/phone/number/date extras are not searched.
- Builder (`fv_pack_points.cpp`): every source field that does not map to a fixed column (blobs excepted) is declared
  as an extra, in source order. Key = lower-cased name with other characters run together into '_'; a key that appears
  twice within one source gets a _2 suffix. Label = FieldDef title, else the name with '_' turned into spaces and the
  first letter capitalised ("operating hours" -> "Operating hours"). Type: phone/url role -> phone/url,
  integer/real -> number, date/datetime -> date, else text. When several sources declare the same key, the first
  declaration wins. A `.fvpoints` source brings its own fields and extras.
- Tests: fv_fvkit +5 (`ASchema3DocumentOpensAndIsSavedAsSchema4`, `ExtraFieldsRoundTripWithTypesAndOrder`,
  `AddFieldAppendsOrReplacesByKey`, `TheInfoSheetListsExtrasAfterTheFixedFields`, `TextExtrasAreFoundBySearch`);
  fv_pack +3 (`UnmatchedGeoJsonFieldsBecomeExtraFields`, `GeoPackageFieldTypesBecomeExtraFieldTypes`,
  `FvpointsSourcesCarryTheirExtraFields`). Suite on main 3684/3684.
- Left for PB16b (done there): Pippin dropping extras on edit, the Peregrine form showing them. pyfvw does not
  expose `extra`/`fields`.

## PB16b as built (2026-12-12)

- PippinKit: `pippin::PointExtraRow` and `PointExtraRows(fields, point, include_empty)`, `PointStore::Fields()`
  (PPPointStore.{h,cpp}). ObjC `PPPointField` (key/label/type, `PPPointFieldType*` constants), `PPPointExtra` (field,
  value, `dialURL`/`webURL` by type; the rules are shared free functions with PPMapPoint's), `PPMapPoint.extraValues`
  (every key, undeclared included; empty values dropped; round-trips through `-mapPoint`), a designated initializer
  with `extraValues:` (the old one stays, empty extras), `-extrasWithFields:includeEmpty:`, `PPMap.pointFields`.
- Swift (iOS and Catalyst, same views): `MapModel` publishes `pointFields`; `PointInfoSheet` "Details" section lists
  non-empty extras in field order, url/phone as links; `PointEditSheet` "Details" section shows every declared field
  with a keyboard by type (number decimal pad, phone, url, date with a YYYY-MM-DD placeholder); `PointDraft` carries
  `extraValues`.
- fvkit: `PointsFeatureLayer::Schema()` is per instance: the six fixed fields, then one FieldDef per declared extra
  (`kFixedFieldCount`); number -> kReal, date -> kDate, url/phone roles; a key that collides with a fixed field name is
  left out. Rebuilt only when the fields change (callers hold references). Values are stored as text: a number writes
  "%.0f" when integral, else %.15g; a stored number that does not parse reads null and a null write leaves it.
  Undeclared keys are kept. Peregrine's generic Edit Point form and attribute table therefore show extras with no
  Peregrine Swift change. `linux-plan.md` LX-PB brief: bullet "Extra point fields in Edit Point (PB16b)".
- Tests: `fv_pippin_test` +2 (`PointStoreExtras.TheSheetModelListsExtrasInDeclaredOrder`,
  `AnEditedPointKeepsItsExtrasAcrossALaunch`), fvkit +1 (`PointsFeatureLayer.ExtraFieldsFollowTheFixedOnes`),
  `fv_deskkit` +1 (`EditPointTest.TheFormShowsAndEditsExtraFields`). Suite 3688/3688.
- Simulator (iPhone 17 Pro, kiawah-cafes pack, fields added by sqlite to a copy, then restored): Retts Bluff info sheet
  showed Operating hours 7am-9pm and a Menu link (`docs/pb16b-info-extras.png`); the editor showed Details with Seats
  (`docs/pb16b-edit-extras.png`); a new pin saved operating_hours "Dawn to dusk". Seats typed "40" saved as 4: the
  simulator typing raced the Save tap, not re-checked. Catalyst build succeeds.
- Open: Peregrine form not driven by hand on the Mac; Catalyst sheets not run by hand; pyfvw still lacks
  extra/fields.

## PB18 as built (2026-12-11)

- `app::PropertyType::kAction` (= 7), `PropertyValue::Action()`: never loaded, saved or reset; `SetProperty` runs it;
  `PropertySpec::label` is the button text. `OptionsPage` skips actions on Restore Defaults/Revert and never goes dirty.
- DeskHost `kFieldAction = 7`, run through `SetOptionValue(kind,page,key,"")`, which returns the error string. Map
  Options `osm.reload_style` "Reload" right after `osm.style` (`kOsmReloadStyleKey`). pyfvw maps "action".
- `VectorMapConfig::osm_style_generation` + `ReloadOsmStyle()`. `VectorBaseMap` keeps the parsed OSM engine across Reset
  while path and generation are unchanged, so a file rewritten on disk draws only after Reload. A reloaded sheet that
  fails to parse is refused; the previous style keeps drawing. In a pack session Reload re-reads the light/dark style
  `ApplyPackStyle` set.
- Peregrine OptionsWindow: button beside the field, "Reload failed" alert. LX-PB brief line in `linux-plan.md`: the GTK
  options window draws `kFieldAction` as a button.
- Tests: fvkit +1, fv_deskkit +4 (the vector-map one needs `testdata/OSM/kiawah.mbtiles`). Suite on main 3676/3676.
- Not done: plugin C ABI type-name table has no "action" (separate decision). By hand on the Mac: edit `style.json`,
  Reload, the map changes.
- A bare worktree lacks gitignored `port/apps/Pippin/fonts/`: 24 DeskKit pack tests and `fv_pippin_test` fail there;
  agents copied fonts in temporarily.

## Open questions

- Osprey (ENC) packs: same container with an `enc/` payload, or out of scope? Proposed: out of
  scope; PB7 shipped without them.
- Hand-edited shipping points (`stage_data.py`'s "existing file wins") stay as they are for the
  shipping packs (PB-D16). A builder job can name a source `.fvpoints`, which PB10 compares.
- PB-D19 names the Lua profile only; tilemaker also takes `config-peregrine.json`. Resolved (Chris,
  2026-12-10): treated like the Lua profile, see PB-D19 and PB13c.
- Tile cache folder (PB-D17) for read-only pbf folders: adopted as `osm-tiles/` beside the catalog database.
