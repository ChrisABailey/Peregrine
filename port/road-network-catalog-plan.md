<!-- SPDX-License-Identifier: LGPL-3.0-or-later
     Copyright (C) 2026 Chris Bailey
     Part of Peregrine, a cross-platform port of FalconView(tm).
     See COPYING.LESSER and NOTICE.md for the full licensing picture. -->

# Road networks in the map data catalog (RN)

Asked for by Chris 2026-12-23: catalogue `.fvroad` road graphs like map files, show where each
one has roads in the coverage overlay, and have Peregrine's routing tools pick the graph that
covers the area being routed instead of the one file named in Map Options. The use case: road
networks for several cities, and routing that works in any of them without naming a file.
RN-D5 and RN-D10 are Chris's (2026-12-23); the rest were taken in the session, for Chris to
confirm.

## What exists

- The catalog scans each data source with one `IFrameEnumerator` per registered format
  (`fvkit/formats/registry.h`: `FormatFactories {make_enumerator, make_raster_source,
  make_elevation_source, describe_frame}`). OSM registers itself beside the built-ins
  (`RegisterOsmFormat`, `fv_osm_format.*`) and already opens files during the scan (`.osm.pbf`
  header bounds), so a non-raster format with only an enumerator and `describe_frame` fits.
  No catalog code knows `.fvroad`.
- `FrameInfo` is one file, one `GeoRect`, one series. `CoverageRow` mirrors it.
- The coverage overlay (`port/packages/coverage-overlay`, `pycoverage`) draws
  `host.series()` / `host.coverage(fmt, area)` and groups formats by `CATEGORIES`.
- `.fvroad` layout (`RoadGraph::Save`): magic, version, flags, node/arc/geometry/name/
  restriction counts, then the node table (lat_e7, lon_e7, osm_id: 16 bytes a node), then arcs.
  Bounds and the grid index are not stored; `Finalize` derives them on load.
- Desktop: `Desk::ResolveRoutePlanner` builds one `RoutePlanner` from the `routing.graph`
  setting and hands the same pointer to every `RouteOverlay` (`SetPlanner`), the moving maps'
  snap to road (`MovingMapRoads`), Map Info's road section (`fv_desk_host.cpp`,
  `desk->route_planner()`) and search (`SearchRequest::planner`, `kRoads`).
- Pippin builds its planner from the pack's own graph (`PPMap.mm`,
  `packPath("routing.graph", ...)`) and calls `RouteOverlay::SetPlanner`. It never reads the
  catalog or the desktop setting. pyfvw exposes `RoutePlanner(graph_path, rules_path)`.

## Decisions (taken in the session, for Chris to confirm)

| # | Question | Decision |
|---|---|---|
| RN-D1 | How a graph enters the catalog | A format `fvroad` in `fv_routing`'s own registration (`RegisterRoadGraphFormat`, called beside `RegisterOsmFormat`), with an enumerator and `describe_frame` only. Series "Road network". The scan reads the header and streams the node table; arcs are never read. |
| RN-D2 | Coverage shape | Occupied cells, not the bounding box: a box claims roads over water and outside a clipped AOI. Square cells on a power-of-two degree grid, the finest size that keeps a graph at or under 4,096 cells (Kiawah about 1/128°, Atlanta about 1/64°, a US-South build about 1/4°). |
| RN-D3 | Where the cells are kept | One catalog row per occupied cell, same `path`, cell bounds, if the catalog accepts several rows per path; otherwise one row per file with the cell mask in a new column. RN1 settles which by reading `Catalog::Scan` and says so in the as-built notes. The file's whole bounds stay available either way, for a fast first test. |
| RN-D4 | Which graph a route uses | The catalogued graph whose cells contain every waypoint; of several, the one with the fewest arcs (loads fastest, and overlapping clips are usually a local pack inside a regional build). If planning on it finds no path, the next candidate is tried before failing. |
| RN-D5 | A route no single graph covers (Chris, 2026-12-23) | Not routed across graphs. The route stays straight-line and the message names the waypoints outside every graph ("Waypoints 4–6 are outside every road network in the catalog"). Stitching graphs on shared OSM node ids is out of scope: the graphs are separate cities. |
| RN-D6 | The Map Options setting | `routing.graph` empty (the new default) means Automatic, from the catalog. A file chosen there pins every route to it, as today, and the catalog is not consulted. |
| RN-D7 | Per-route memory | A route keeps the graph it was planned on (path in the route's runtime state, not the `.fvrte` file) so a drag replans on the same graph (RE-D5). A drag outside that graph draws the ghost straight leg with the RN-D5 message; it does not switch graphs mid-drag. Release, or an explicit Replan, re-resolves. |
| RN-D8 | Loaded graphs | A planner cache in DeskKit keyed by path, at most 3 graphs loaded; the least recently used one that no open route or moving map holds is dropped first. A file changed on disk (catalog rescan sees a new size or mtime) drops its planner. |
| RN-D9 | Pippin and the shared RouteKit API | Additive only. `RouteOverlay` gains an optional resolver `std::function<const RoutePlanner*(const RouteDoc&)>`; when it is unset the overlay uses `SetPlanner` exactly as today. Pippin sets no resolver, reads no catalog, and its packs and `stage_data.py` output are unchanged. pyfvw keeps `RoutePlanner(graph_path, ...)`. |
| RN-D10 | A road network is not a map (Chris, 2026-12-23) | A graph does not render itself, so `fvroad` joins no `MapGroup`: it is not in the map menu, the map-type list, the scale ladder or the base-map renderer, and a catalog holding only graphs offers no map type. It is visible only where coverage is the point: the coverage overlay's tree and drawing, Map Info's frame list, and Data Sources, where a folder of graphs is added as a "Road networks" source like any other. |

Other users of the desktop planner:

- Moving map snap to road: the graph whose cells contain ownship, re-resolved when ownship
  leaves them; it may load a graph (the feed needs roads while it runs).
- Map Info road section (MI-D4): a loaded graph that covers the click. A click does not load a
  graph.
- Search `kRoads`: every loaded graph that covers the search area; none loaded means the pinned
  graph if set, else no road results (unchanged message).
- Road graph overlay (debug view): follows the planner of the selected route, else the pinned
  graph.

## Steps

| Step | What | Tests | Status |
|---|---|---|---|
| RN1 | `fvroad` format: header + node-table reader (`RoadGraph::ReadSummary(path)` → counts, has_elevation, bounds, cells per RN-D2), enumerator, `describe_frame` (version, counts, elevation, restrictions, cell size, build date if the header has one). Catalog storage per RN-D3. | fv_routing: summary of `kiawah.fvroad` matches the loaded graph's bounds and node count; a truncated file fails with a status, not a crash; cells cover every node and no cell is empty. Catalog: a scan of `testdata/OSM` lists both graphs. DeskKit: with graphs catalogued, `MapGroups::WithData` and the map menu are unchanged (RN-D10). | |
| RN2 | Coverage overlay: Routing category with "Road network" under it, drawn as cells; Map Info lists the graph among the frames under the point. | coverage_overlay_pytest: the Kiawah graph's cells are drawn and toggle from the tree; fv_deskkit: Map Info frames include the `.fvroad` with its summary rows. | |
| RN3 | DeskKit graph resolver and planner cache (RN-D4, D6, D8): `RoadNetworks::Resolve(waypoints)`, `PlannerFor(path)`, Automatic in Map Options. | Two overlapping graphs pick the smaller; waypoints outside every graph name the gap; a pinned graph is used without a catalog query; a cache of 3 drops the least recently used unheld graph; a rewritten file drops its planner. | |
| RN4 | RouteKit resolver hook (RN-D9) and per-route graph (RN-D7); Desk wires it. Moving map, Map Info, search and the road graph overlay per the list above. | RouteKit: an overlay without a resolver behaves as today (existing single-planner tests unchanged); a drag stays on its route's graph and a drag off it ghosts with the message. DeskKit: two routes in two cities plan on two graphs; snap to road switches graph when ownship crosses. Pippin simulator build and its route tests pass. | |
| RN5 | Linux brief in `linux-plan.md` (row LX-RN): the Routing category in the coverage tree and the Automatic road network option; no new GTK window. | — | |

RN1 and RN3 touch different libraries and can run in parallel; RN2 needs RN1, RN4 needs RN3.

## Open

- Whether a graph carries its build date and source extract in the header (it does not today);
  adding them is a format version bump and belongs with the next pack-builder change, not here.
- A combined "all networks" planner over several graphs (RN-D5) if rides across clips become
  common.
