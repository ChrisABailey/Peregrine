# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

"""Map data coverage: the area of every catalogued map file, outlined on the map.

Modelled on FalconView's coverage overlay. The catalog's map series are listed
under the layer in the layer manager as a tree of map type, product and scale
(Raster > CADRG > GNC 1:5 M), each with a check box. Every file of a shown
series is drawn as a rectangle in that series' colour; hovering a tile shows
the path of the file under the cursor, and Get Info lists every file there.
The editor adds a toolbar palette (Show All, Hide All, Fill Tiles, Refresh).
"""

import math

import pyfvw

GeoPoint = pyfvw.geo.GeoPoint
GeoRect = pyfvw.geo.GeoRect
app = pyfvw.app

#: Map type rows, in tree order: (category id, label, {format key: product label}).
CATEGORIES = [
    ("raster", "Raster", {"cadrg": "CADRG", "geotiff": "GeoTIFF", "tiros": "TIROS",
                          "gpkg": "GeoPackage"}),
    ("elevation", "Elevation", {"dted": "DTED", "dted-shaded": "DTED (shaded)",
                                "lidar": "Lidar", "lidar-shaded": "Lidar (shaded)"}),
    ("osm", "OpenStreetMap", {"osm": "OpenStreetMap"}),
    ("enc", "ENC", {"enc": "ENC"}),
    ("vector", "Vector", {"vpf": "VPF"}),
]
OTHER = ("other", "Other")

#: Series colours, assigned in tree order and repeated past the end.
PALETTE = [
    (230, 25, 75), (60, 140, 220), (255, 160, 20), (60, 180, 75), (145, 30, 180),
    (240, 50, 230), (0, 160, 160), (170, 110, 40), (128, 128, 0), (0, 0, 128),
]
CASING_COLOR = (255, 255, 255, 150)  # keeps outlines readable over a busy chart
FILL_ALPHA = 40
MAX_TILES_PER_FRAME = 20000
DENSIFY_DEG = 1.0  # tile edges longer than this are drawn as curves
MAX_EDGE_POINTS = 32


def category_of(fmt):
    """(category id, category label, product label) for a catalog format key."""
    for cid, label, products in CATEGORIES:
        if fmt in products:
            return cid, label, products[fmt]
    return OTHER[0], OTHER[1], fmt.upper()


def split_bounds(b):
    """The tile's bounds as one or two boxes that do not cross the antimeridian."""
    if b.ur.lon >= b.ll.lon:
        return [(b.ll.lat, b.ll.lon, b.ur.lat, b.ur.lon)]
    return [(b.ll.lat, b.ll.lon, b.ur.lat, 180.0), (b.ll.lat, -180.0, b.ur.lat, b.ur.lon)]


def contains(b, lat, lon):
    """True when (lat, lon) is inside the tile's bounds."""
    return any(s <= lat <= n and w <= lon <= e for s, w, n, e in split_bounds(b))


def area_deg2(b):
    """The tile's area in square degrees, for picking the finest of several tiles."""
    return sum((n - s) * (e - w) for s, w, n, e in split_bounds(b))


def format_size(n):
    """A byte count as "12.3 MB"."""
    for unit in ("bytes", "KB", "MB", "GB"):
        if n < 1024 or unit == "GB":
            return ("%d %s" % (n, unit)) if unit == "bytes" else ("%.1f %s" % (n, unit))
        n /= 1024.0
    return "%d bytes" % n


class SeriesEntry:
    """One catalog series as a leaf of the tree, with its draw colour."""

    def __init__(self, row, color):
        self.id = row.id
        self.format = row.format
        self.name = row.display_name or row.series_key
        self.scale_denom = row.scale_denom
        self.key = "%s|%s" % (row.format, self.name)  # survives a rescan; series ids do not
        self.color = color
        self.files = 0


class Coverage(pyfvw.overlay.Overlay):
    """The coverage overlay; one instance, toggled from the Overlay menu."""

    def __init__(self):
        super().__init__("Map Coverage")
        self.series = {}     # series id -> SeriesEntry
        self.tree = []       # [(category id, label, [(product label, [SeriesEntry])])]
        self.hidden = set()  # SeriesEntry.key of each hidden series
        self.fill = False
        self.line_width = 2

    # MARK: Catalog

    def on_host_changed(self):
        """Re-reads the catalog's series when the overlay joins a window or the catalog changes."""
        self.reload()

    def reload(self):
        """Rebuilds the series tree from the host's catalog."""
        try:
            rows = self.host.series()
        except pyfvw.FvError:
            rows = []
        order = {cid: i for i, (cid, _, _) in enumerate(CATEGORIES)}
        rows = sorted(rows, key=lambda r: (order.get(category_of(r.format)[0], len(order)),
                                           category_of(r.format)[2], -r.scale_denom,
                                           r.display_name))
        counts = self._count_files({r.format for r in rows})
        # The catalog keeps a series row after its last file is gone; those are left out.
        rows = [r for r in rows if counts.get(r.id, 0) > 0]
        self.series = {}
        cats = {}
        for i, r in enumerate(rows):
            entry = SeriesEntry(r, PALETTE[i % len(PALETTE)])
            entry.files = counts[r.id]
            self.series[r.id] = entry
            cid, clabel, product = category_of(r.format)
            products = cats.setdefault(cid, (clabel, {}))[1]
            products.setdefault(product, []).append(entry)
        self.tree = [(cid, cats[cid][0], list(cats[cid][1].items()))
                     for cid in [c for c, _, _ in CATEGORIES] + [OTHER[0]] if cid in cats]
        try:
            self.host.sublayers_changed()
        except pyfvw.FvError:
            pass

    def _count_files(self, formats):
        """The number of catalogued files of each series of ``formats``, by series id."""
        counts = {}
        for fmt in formats:
            try:
                rows = self.host.coverage(fmt)
            except pyfvw.FvError:
                continue
            for r in rows:
                counts[r.series_id] = counts.get(r.series_id, 0) + 1
        return counts

    def shown_series(self):
        """The series ids drawn now."""
        return {sid for sid, e in self.series.items() if e.key not in self.hidden}

    def tiles_in(self, area, shown=None):
        """(SeriesEntry, CoverageRow) for every file of a shown series meeting ``area``."""
        shown = self.shown_series() if shown is None else shown
        out = []
        for fmt in sorted({self.series[sid].format for sid in shown}):
            try:
                rows = self.host.coverage(fmt, area)
            except pyfvw.FvError:
                continue
            out.extend((self.series[r.series_id], r) for r in rows if r.series_id in shown)
        return out

    def tiles_at(self, proj, x, y):
        """The shown tiles under surface point (x, y), finest first."""
        try:
            at = proj.surface_to_geo(x, y)
        except pyfvw.FvError:
            return []
        eps = 1e-7
        probe = GeoRect(ll=GeoPoint(at.lat - eps, at.lon - eps), ur=GeoPoint(at.lat + eps, at.lon + eps))
        hits = [(e, r) for e, r in self.tiles_in(probe) if contains(r.bounds, at.lat, at.lon)]
        hits.sort(key=lambda h: area_deg2(h[1].bounds))
        return hits

    # MARK: Sublayers

    def sublayers(self):
        """Map type > product > series. A map type with one product lists its series directly."""
        node = app.SublayerNode
        out = []
        for cid, clabel, products in self.tree:
            def leaf(e):
                detail = "%d file%s" % (e.files, "" if e.files == 1 else "s")
                return node(e.key, e.name, shown=e.key not in self.hidden, detail=detail)
            if len(products) == 1:
                children = [leaf(e) for e in products[0][1]]
            else:
                children = [node("%s/%s" % (cid, p), p, children=[leaf(e) for e in entries])
                            for p, entries in products]
            out.append(node(cid, clabel, children=children))
        return out

    def set_sublayers_shown(self, ids, shown):
        """Shows or hides the series whose keys are ``ids``."""
        for key in ids:
            if shown:
                self.hidden.discard(key)
            else:
                self.hidden.add(key)

    def set_all_shown(self, shown):
        """Shows or hides every series, as the editor's Show All and Hide All do."""
        self.set_sublayers_shown([e.key for e in self.series.values()], shown)
        self.host.sublayers_changed()
        self.host.redraw()

    # MARK: Drawing

    def on_draw(self, proj, canvas):
        try:
            width = max(1, int(round(self.line_width * self.host.display_scale)))
        except pyfvw.FvError:
            width = self.line_width
        tiles = self.tiles_in(proj.bounds)
        # Coarse series first, so finer tiles draw on top of the ones they sit in.
        tiles.sort(key=lambda t: -t[0].scale_denom)
        for entry, row in tiles[:MAX_TILES_PER_FRAME]:
            outline = entry.color + (255,)
            fill = entry.color + (FILL_ALPHA,) if self.fill else None
            dash = [4.0, 3.0] if row.tile_status == "missing" else []
            self._draw_tile(proj, canvas, row.bounds, fill, outline, width, dash)

    def _draw_tile(self, proj, canvas, bounds, fill, outline, width, dash):
        for s, w, n, e in split_bounds(bounds):
            ring = self._ring(proj, s, w, n, e)
            if len(ring) < 3:
                continue
            if fill is not None:
                canvas.fill_polygon([ring], fill=fill)
            closed = ring + [ring[0]]
            canvas.draw_lines(closed, CASING_COLOR, width + 2, dash)
            canvas.draw_lines(closed, outline, width, dash)

    @staticmethod
    def _ring(proj, s, w, n, e):
        """The box's outline in surface pixels; long edges get intermediate points."""
        steps_lat = max(1, min(MAX_EDGE_POINTS, int(math.ceil((n - s) / DENSIFY_DEG))))
        steps_lon = max(1, min(MAX_EDGE_POINTS, int(math.ceil((e - w) / DENSIFY_DEG))))
        geo = ([(s, w + (e - w) * i / steps_lon) for i in range(steps_lon)] +
               [(s + (n - s) * i / steps_lat, e) for i in range(steps_lat)] +
               [(n, e - (e - w) * i / steps_lon) for i in range(steps_lon)] +
               [(n - (n - s) * i / steps_lat, w) for i in range(steps_lat)])
        ring = []
        for lat, lon in geo:
            try:
                x, y = proj.geo_to_surface(GeoPoint(lat, lon))
            except pyfvw.FvError:
                return []
            ring.append((int(round(x)), int(round(y))))
        return ring

    # MARK: Picking

    def hit_test_point(self, proj, x, y, tolerance_px):
        """One hit for the finest tile under the cursor; its tool tip is the file's path."""
        hits = self.tiles_at(proj, x, y)
        if not hits:
            return []
        entry, row = hits[0]
        tip = row.path
        if len(hits) > 1:
            tip += "\n+%d more under the cursor (Get Info lists them)" % (len(hits) - 1)
        status = "%s: %s" % (entry.name, row.path)
        # A tile is an area: it never outranks a point or line drawn over it.
        return [app.HitItem(feature=row.id, distance_px=float(tolerance_px),
                            hint=app.HintText(tip, status))]

    def item_info(self, proj, x, y, tolerance_px):
        """Get Info: every shown file under the point, finest first."""
        hits = self.tiles_at(proj, x, y)
        if not hits:
            return None
        sheet = app.ItemInfoSheet("Map Coverage")
        for entry, row in hits:
            section = "%s %s" % (category_of(entry.format)[2], entry.name)
            sheet.row(section, "File", row.path)
            if row.source_path:
                sheet.row(section, "Built from", row.source_path)
            if row.tile_status:
                sheet.row(section, "Tiles", row.tile_status)
            if row.size_bytes > 0:
                sheet.row(section, "Size", format_size(row.size_bytes))
            b = row.bounds
            sheet.row(section, "South-west", "%.5f, %.5f" % (b.ll.lat, b.ll.lon))
            sheet.row(section, "North-east", "%.5f, %.5f" % (b.ur.lat, b.ur.lon))
        return sheet

    def menu_items(self, proj, x, y):
        """Hide the series under the cursor, or show only it."""
        hits = self.tiles_at(proj, x, y)
        if not hits:
            return []
        entry = hits[0][0]
        node = app.MenuNode
        return [
            node("Hide %s Coverage" % entry.name, lambda: self._hide(entry)),
            node("Show Only %s Coverage" % entry.name, lambda: self._only(entry)),
        ]

    def _hide(self, entry):
        self.set_sublayers_shown([entry.key], False)
        self.host.sublayers_changed()
        self.host.redraw()

    def _only(self, entry):
        self.set_sublayers_shown([e.key for e in self.series.values()], False)
        self.set_sublayers_shown([entry.key], True)
        self.host.sublayers_changed()
        self.host.redraw()

    # MARK: Properties

    def properties_schema(self):
        return [
            {"key": "fill", "label": "Fill tiles", "group": "Style", "type": "bool", "default": False},
            {"key": "line_width", "label": "Outline width", "group": "Style", "type": "int",
             "default": 2, "min": 1, "max": 6},
        ]

    def read_property(self, key):
        return {"fill": self.fill, "line_width": self.line_width}[key]

    def write_property(self, key, value):
        if key == "fill":
            self.fill = value
        elif key == "line_width":
            self.line_width = value


class CoverageEditor(app.OverlayEditor):
    """The palette shown while the coverage editor is active."""

    def tools(self):
        cov = self.edited
        node = app.MenuNode
        has = cov is not None and bool(cov.series)
        return [
            node("Show All", lambda: cov.set_all_shown(True), icon="resources/show_all.svg",
                 enabled=has and bool(cov.hidden)),
            node("Hide All", lambda: cov.set_all_shown(False), icon="resources/hide_all.svg",
                 enabled=has and len(cov.hidden) < len(cov.series)),
            node("Fill Tiles", self._toggle_fill, icon="resources/fill.svg",
                 enabled=cov is not None, checked=cov is not None and cov.fill),
            node("Refresh", self._refresh, icon="resources/refresh.svg", enabled=cov is not None),
        ]

    def _refresh(self):
        cov = self.edited
        if cov is not None:
            cov.reload()
            cov.host.redraw()

    def _toggle_fill(self):
        cov = self.edited
        if cov is not None:
            cov.fill = not cov.fill
            cov.host.redraw()
