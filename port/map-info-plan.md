# Map Info: what is under the cursor (MI)

Asked for by Chris 2026-12-22: a right click on Peregrine's map shows as much metadata as can be
found about the point: the OSM features under the cursor, topmost drawn first; the road network
there when a route is open; for raster maps, the file and the map source's own metadata.
MI-D1..MI-D6 were taken in the session, for Chris to confirm.

## What exists

- `Desk::MapContextMenu` composes the right-click menu from the overlays under the point
  (`PickSession::BuildContextMenu`), each section ending in **Get Info…** when the overlay has the
  `app::ItemInfo` capability. The sheet (`app::ItemInfoSheet`: title, rows of section/key/value) is
  shown by `ItemInfoWindow.swift`, which scrolls and puts a heading on each section.
- The base map is not an overlay. `DeskHost::Impl::base` (`BaseMapRenderer`) draws it on the render
  worker under `base_mu`, and `VectorBaseMap` keeps the renderer's `PickIndex` of what it drew; the
  hover hint (`HintAt`) is its only reader today.
- `IVectorSource::Describe` returns every attribute a feature carries. For OSM that is every tag
  the tile profile wrote (`OsmVectorSource::Describe`), plus the tile z/x/y.
- `RoutePlanner::graph()` is the loaded road graph; `RoadGraph::NearestArcPoint` finds the arc
  under a point.
- `IRasterSource` has no metadata call; `CoverageRow` has the frame's path, size, bounds, series.

## Decisions

- **MI-D1** (replaced by MI-D8–D15) One **Map Info…** item, in its own section at the bottom of the right-click menu (the
  base map is under every overlay). It opens one Get Info sheet for the point: a Location section,
  then one section per feature under the cursor in draw order, topmost first, then the road network
  and the map frame. One sheet rather than a menu item per feature, so the drill-down reads top to
  bottom in one window.
- **MI-D2** Everything drawn under the cursor is listed, fills included (landuse, water, buildings
  under a road), up to 40 features. The base-map pick tolerance is 4 points: a right click aims.
- **MI-D3** OSM tags are what the tiles carry. `config-peregrine.json` has `include_ids: false`, so
  the tiles have no OSM ids and the full tag set from the source `.osm.pbf` is out of reach; MI5
  decides whether to turn ids on.
- **MI-D4** The road network section appears when the route planner's graph is loaded (a route is
  open). It lists the nearest arc within the tolerance in both directions of travel: name, class,
  length, speed, access, bike provision and route, surface, lanes, signal, grade, node ids.
- **MI-D5** The sheet is built when the menu opens, so the item shows what was under the cursor at
  the click even if a frame lands before it is chosen.
- **MI-D6** The core builds the sheet (`fv_desk_map_info.h`); shells show it with the Get Info
  window they already have. No Swift change for MI1–MI3.

- **MI-D7** `include_ids` stays false in `config-peregrine.json`. Measured 2026-12-22 on the
  Kiawah extract (tilemaker, same profile, same bbox): ids add 7% to tile bytes (793,632 to
  850,235 over 106 tiles). The same config builds Pippin packs, so the cost lands on phones and
  changes what a pack rebuild stages. Ids alone do not give the full tag set: that needs a
  lookup into the source `.osm.pbf`, which a click cannot afford without an id index built
  beside the tiles (a 4 GB US-South extract cannot be scanned per click). Roads already carry
  OSM node ids through the route graph (MI2). Revisit if a Peregrine-only profile appears, or
  if an id index is built for another reason.

## Steps

| Step | What | Status |
|------|------|--------|
| MI1 | Vector base map (OSM, and DNC/ENC for free): `VectorBaseMap::FeaturesAt`, `MapInfoSheet` builder, **Map Info…** in `DeskHost::OpenMapMenu`, `Desk::ShowItemInfo(sheet)`; tests | done 2026-12-22; `FeaturesAt` checked on the Kiawah tiles, checked by hand by Chris 2026-12-23 |
| MI2 | Road network rows (`RouteKit/fv_road_info.h`) from the planner's graph; both directions, access, grade, end nodes with OSM ids | done 2026-12-22, checked by hand by Chris 2026-12-23 |
| MI3 | Raster: the frames under the point from the worker's catalog (path, size, series, scale, bounds, source); then a metadata call per format: CADRG/RPF headers (producer, edition, dates, security), GeoTIFF tags and GeoKeys, MBTiles `metadata`, DTED UHL/DSI | done 2026-12-22: `FormatFactories::describe_frame` for cadrg, geotiff, dted, dted-shaded, gpkg and osm (MBTiles metadata and provenance); frames listed for vector and raster products alike, up to 8. CADRG significant and compilation dates live in the A.TOC, not the frame file, so are not shown; no reader for enc, vpf, tiros or lidar. Checked by hand by Chris 2026-12-23 |
| MI4 | Linux brief (`linux-plan.md` § Map Info, row LX-MI): the GTK shell needs a Get Info window if it has none | done 2026-12-22: GTK has neither the right-click map menu nor a Get Info window; the brief covers both |
| MI5 | Decide `include_ids` in the tile profile; with ids, the sheet can name the OSM way/node and read its full tags from the source extract | decided 2026-12-22 (MI-D7): stays off, for Chris to confirm |

## One Get Info entry per source (MI6–MI9)

Asked for by Chris 2026-12-23: the road network leaves the Map Info sheet and becomes its own
menu choice, and every Get Info source (a map or an overlay) is offered the same way. Each
source names itself ("OpenStreetMap", "Feature Layer", "Road Network", "Route"). One source at
the point gives **OpenStreetMap Info…**; two or more give **Get Info ▸** with one item per
source. This replaces MI-D1's single sheet and the "Get Info: <title>…" items.

| # | Question | Decision |
|---|---|---|
| MI-D8 | Who takes part (Chris) | Every overlay with `app::ItemInfo` that has an item at the point, the base map, and the road network. A source with nothing at the point is left out. |
| MI-D9 | Menu shape (Chris) | One source: a single item "<Name> Info…". Two or more: "Get Info" with a submenu, one "<Name>…" per source. In its own section at the bottom of the menu. |
| MI-D10 | Where a source's name comes from | `ItemInfoSheet::source`, set by the source. Overlays: Route, Points, Feature Layer, AIS; a Python or C plugin overlay gets its overlay type's display name when it sets none. Base map: the selected map type's title from the map groups ("OpenStreetMap", "ENC", "CADRG"…). Road network: "Road Network". The sheet's `title` stays the item's own name, shown in the window. |
| MI-D11 | Two sources with the same name | Each adds its layer's name after an en dash: "Feature Layer – cafes…", "Feature Layer – parks…". |
| MI-D12 | Order in the submenu | Overlays topmost first, as drawn; then the road network; then the base map, which is under everything. |
| MI-D13 | What stays in the overlay sections | An overlay's own commands (`ContextMenu`) and its **Edit <Item>…** stay in its section above, as today: they act, they do not inform. Only Get Info moves. |
| MI-D14 | The base map's sheet | Location, the features under the cursor and the map frames (MI1, MI3); no road rows. |
| MI-D15 | The road network's sheet | Its own sheet, titled with the road's name: the MI2 rows plus the graph file. It takes part when a loaded graph has a road within the tolerance; with the road-network catalog (RN4) that is the graph that covers the point. A right click does not load a graph. |
| MI-D16 | Who names an entry (Chris 2026-12-23) | The overlay or map, per item: `InfoAt` gets the point and may set `ItemInfoSheet::source` from what is there (an analysis overlay can name a line and an area differently). Unset, the entry is the overlay's own name (`Overlay::Name()`), then its type's name. The built-in overlays set none, so the menu shows layer names ("cafes…", "Ride to Beach…"); this replaces MI-D10's fixed overlay names. C plugins set it with `fv_info::source` (API 2.2). MI-D11's " – <layer>" is added only when the layer's name differs from the entry's. |

| Step | What | Tests | Status |
|------|------|-------|--------|
| MI6 | `ItemInfoSheet::source`; built-in overlays name themselves; plugin default; `Desk::MapContextMenu` collects info entries apart from the sections and composes them per MI-D9, D11, D12 | fv_deskkit: one source gives "<Name> Info…"; two give a Get Info submenu in MI-D12 order; duplicate names get the layer name; Edit items stay in their sections; an overlay with no item at the point is left out | done 2026-12-23 (2a2b9d23): `AppendGetInfo` and a `MapContextMenu(x, y, &info)` overload; Python sheets expose `source`, C `fv_info` has no setter, so C plugins get the type name. `DeskRouteKey.TheKeyFollowsTheCurrentRoute` failed once under `ctest -j8`, passed on rerun (possible flake) |
| MI7 | Split the Map Info sheet: `DeskHost::OpenMapMenu` contributes the base map (MI-D14) and the road network (MI-D15) as two sources | fv_deskkit: the base-map sheet has no road rows; with a route open, Road Network appears with the road's rows; with none, it does not | done 2026-12-23 (48b30821): **Map Info…** removed; an unnamed road is titled with its class tag, else "Road"; base-map source falls back to the product format. 3768/3768 on macOS; hand check is MI8 |
| MI8 | Peregrine mac: hand check only; the Swift menu already builds submenus from entry depth (`MapCanvasView.swift`) | Chris, by hand | done 2026-12-23: checked by Chris in Peregrine mac, working |
| MI9 | Linux brief: update LX-MI in `linux-plan.md` for the Get Info submenu | — | done 2026-12-23: § Map Info and the LX-MI row describe per-source Get Info and the submenu |
