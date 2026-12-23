#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

"""Stage Pippin's offline data pack (Pippin plan, P1).

Pippin is offline BY CONSTRUCTION: there is no network code in v1, so
everything the app reads has to be inside the .app bundle. This script
assembles that bundle directory out of the working tree.

    python3 port/apps/Pippin/stage_data.py            # stage, then verify
    python3 port/apps/Pippin/stage_data.py --check    # verify only
    python3 port/apps/Pippin/stage_data.py --release  # the pack that ships
    python3 port/apps/Pippin/stage_data.py --regen-points   # redo the points
    python3 port/apps/Pippin/stage_data.py --region atlanta # another region
    python3 port/apps/Pippin/stage_data.py --region charleston-enc  # ENC charts
    python3 port/apps/Pippin/stage_data.py --region tampa-enc       # ENC, Tampa Bay

TWO OF THOSE FLAGS ARE ABOUT WHAT MUST NOT HAPPEN BY ACCIDENT. `--release`
leaves out the rows that exist to measure the app rather than to ride with it
(today: the 407 KB demo ride, reachable only from a `#if DEBUG` launch
argument). And the point set is NOT rewritten when the pack already has one,
because the shipping set is hand-edited and lives nowhere else — `Data/` is
git-ignored, so a silent rewrite is a silent loss. `--regen-points` is the
deliberate way back to the generated stand-in.

The pack itself (`port/apps/Pippin/Data/`) is GIT-IGNORED — it is a few MB of
build artifacts cut out of git-ignored `testdata/`, and the repo has been
through one purge of committed binaries already. What is tracked is this
script, `pippin.ini`, and `README.md`: the pack is reproducible from them.

THE MANIFEST IS BELOW AND IS THE POINT OF THE FILE. Adding an asset means
adding a row, and every row that `pippin.ini` names by a bundle-relative path
is checked to exist after staging — a settings key pointing at nothing is the
failure mode a phone reports as a blank map at 3 pm on a bike.
"""

import argparse
import configparser
import glob
import datetime
import json
import os
import shutil
import sqlite3
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))


class Item:
    """One staged file: where it comes from, where it lands, why it is here."""

    def __init__(self, src, dst, why, required=True, debug_only=False,
                 transform=None):
        self.src = src      # repo-relative
        self.dst = dst      # pack-relative
        self.why = why
        self.required = required
        # `transform(src, dst)` writes the staged file in place of a copy.
        self.transform = transform
        # A measuring instrument rather than a feature: staged for
        # development and left out by `--release`, because nothing a rider
        # can reach names it. See `--release` in `main`.
        self.debug_only = debug_only


# The rows every region shares. A region's own rows are in REGIONS below.
COMMON = [
    Item("port/Osm/styles/osm-beach-style.json", "osm-beach-style.json",
         "the look pippin.ini selects: Kiawah Trails"),
    Item("port/Osm/styles/style.json", "style.json",
         "the alternative look: CyclOSM"),
    # The sheet both OSM styles' `sprite` names. That value is RELATIVE, and the
    # engine resolves it against the directory of the style file it read — so
    # the sheet has to land in `symbols/` beside the style, under the sheet's
    # own two names. Both halves are required: PngSymbolLibrary opens the
    # sheet as a .png/.json PAIR, and half a pair is no sheet at all.
    Item("port/Osm/styles/symbols/osm-liberty-topo.png",
         "symbols/osm-liberty-topo.png",
         "the icon artwork the styles' `sprite` points at"),
    Item("port/Osm/styles/symbols/osm-liberty-topo.json",
         "symbols/osm-liberty-topo.json",
         "and its index, without which the artwork is one opaque bitmap"),
    Item("port/Osm/styles/osm-beach-style-dark.json", "osm-beach-style-dark.json",
         "the dark look, drawn while the phone is in dark mode"),
    # The dark look's own sheet: the shared one with the marsh tufts muted.
    Item("port/Osm/styles/symbols/kiawah-dark.png", "symbols/kiawah-dark.png",
         "the dark look's icon artwork"),
    Item("port/Osm/styles/symbols/kiawah-dark.json", "symbols/kiawah-dark.json",
         "and its index"),
    Item("port/Osm/styles/osm-bike-style.json", "osm-bike-style.json",
         "the bike look Atlanta uses, and PPMap's fallback without osm.style"),
    Item("port/Routing/rules/bike-weights-beach.json", "bike-weights-beach.json",
         "the cost rules the walk and cycle profiles come out of"),
    # The label face and its licence, which travel together: the Bitstream
    # Vera licence DejaVu is under permits redistribution only with the
    # notice attached, so staging the TTF without LICENSE_DEJAVU would ship
    # a font we do not have permission to ship.
    Item("port/apps/Pippin/fonts/DejaVuSans.ttf", "fonts/DejaVuSans.ttf",
         "the label face; iOS gives an app no readable path to a system one"),
    Item("port/apps/Pippin/fonts/LICENSE_DEJAVU", "fonts/LICENSE_DEJAVU",
         "and the licence that lets it be in the bundle at all"),
]

KIAWAH_ROWS = [
    Item("testdata/OSM/kiawah.mbtiles", "kiawah.mbtiles",
         "the map, cut from us-south by port/tools/mbtiles_cut.py"),
    Item("testdata/OSM/kiawah.fvroad", "kiawah.fvroad",
         "the road graph, built by fvgraph HONOURING access"),
    # The demo feed: a real 28-minute Kiawah ride, so the ownship can be seen
    # on a phone nowhere near the island. In the pack rather than the Xcode
    # target because it is data the settings file names, and everything
    # pippin.ini names lives here.
    Item("testdata/kiawah_cycle.gpx", "kiawah_cycle.gpx",
         "the demo feed: a real ride, replayed at the speed it was ridden",
         debug_only=True),
    # NOAA's tide predictions, fetched once by port/tools/fetch_tides.py so
    # staging itself stays offline. Public domain.
    Item("testdata/tides/8667062.json", "tides.json",
         "five years of predicted high and low water at Kiawah River Bridge"),
    Item("port/apps/Pippin/pippin.ini", "pippin.ini",
         "the settings file, every path in it bundle-relative"),
]

# Atlanta: a 20-mile square of intown Atlanta. The tiles are a tilemaker run
# with the peregrine profile over an osmium cut of the us-south extract; the
# graph is `fvgraph build` over the same cut, honouring access, with no beach.
# See README.md, "Another region".
ATLANTA_BOUNDS = "-84.61,33.67,-84.25,33.97"

ATLANTA_INI = {
    "pippin.mbtiles": '"atlanta.mbtiles"',
    "pippin.home_bounds": '"%s"' % ATLANTA_BOUNDS,
    "points.seed": '"atlanta.fvpoints"',
    "search.initial_text": '"Peach"',
    "routing.graph": '"atlanta.fvroad"',
    # City Rules: private ways are a last resort, not the island's network.
    "routing.rules": '"bike-weights-city.json"',
    "osm.style": '"osm-bike-style.json"',
    "osm.style_dark": '"osm-bike-style-dark.json"',
    # A city grid puts the next street closer than Kiawah's cul-de-sacs do.
    "routing.pick_radius_m": "30",
    # Downtown; the forecast is the same anywhere in the box.
    "wind.lat": "33.749",
    "wind.lon": "-84.388",
}

# Inland: no tide table and no beach, so the tide card and the beach gate stay
# off. No demo ride either; the Kiawah track would replay 400 km away.
ATLANTA_DROP = ["tides", "beach", "movingmap.demo_track"]

# Atlanta only: one read-only layer of cafes, the OSM "cafe" POIs of Georgia
# (Geofabrik free shapefile) styled in Peregrine and cut to the tile pack's
# bounds. The template's comment-only [layers] section is replaced by this one.
ATLANTA_LAYER = "layers/atlanta-cafes.gpkg"
ATLANTA_LAYERS_APPEND = """
[layers]
# Read-only feature layers drawn over the map; the menu offers one switch each.
files = "%s"
""" % ATLANTA_LAYER


def region_ini(values, drop, append=""):
    """A transform that stages pippin.ini with some keys reset and some removed.

    `values` maps dotted keys to the literal text after `=`; each must already
    exist in pippin.ini, so a renamed key fails here rather than on a phone.
    `drop` names whole sections or dotted keys. Comments are kept as written.
    `append` is text added at the end, for sections pippin.ini does not have.
    """
    def write(src, dst):
        out, section, seen, skipping = [], "", set(), False
        with open(src) as f:
            for line in f:
                stripped = line.strip()
                if stripped.startswith("[") and stripped.endswith("]"):
                    section = stripped[1:-1]
                    skipping = section in drop
                if skipping:
                    continue
                key = stripped.split("=", 1)[0].strip()
                dotted = "%s.%s" % (section, key)
                if "=" in stripped and not stripped.startswith("#"):
                    if dotted in drop:
                        continue
                    if dotted in values:
                        line = "%s = %s\n" % (key, values[dotted])
                        seen.add(dotted)
                out.append(line)
        unknown = sorted(set(values) - seen)
        if unknown:
            raise SystemExit("pippin.ini has no %s to set" % ", ".join(unknown))
        with open(dst, "w") as f:
            f.writelines(out)
            f.write(append)
    return write


# ENC charts: the Charleston fixture's eight S-57 cells, drawn with S-52
# symbology instead of the OSM map. The S-52 library and the S-57 catalogue
# travel in `s52/`; base cells only, since update files are not applied.
ENC_FIXTURE = "testdata/enc"
ENC_S52_FILES = ["chartsymbols.xml", "rastersymbols-day.png",
                 "rastersymbols-dusk.png", "rastersymbols-dark.png",
                 "s57attributes.csv", "s57expectedinput.csv",
                 "s57objectclasses.csv"]
CHARLESTON_BOUNDS = "-79.98,32.70,-79.86,32.82"

CHARLESTON_ENC_INI = {
    "movingmap.min_course_speed_mps": "0.5",
    "routing.legs": '"rhumb"',
    "pippin.home_bounds": '"%s"' % CHARLESTON_BOUNDS,
    "points.seed": '"charleston.fvpoints"',
    "search.initial_text": '""',
}
# No tide card or wind: operators carry their own tide and weather sources.
CHARLESTON_ENC_DROP = ["pippin.mbtiles", "routing.graph", "beach",
                       "osm.style_dark", "tides", "wind"]
CHARLESTON_ENC_APPEND = """
[enc]
# The base map is these S-57 cells (any directory with *.000 below it) instead
# of pippin.mbtiles. data_dir holds the S-52 library and S-57 catalogue.
cells = "enc"
data_dir = "s52"
# The camera's zoom range, which an OSM pack takes from its pyramid.
min_zoom = 5
max_zoom = 18
"""

# Charleston only: one read-only feature layer of named places downtown, made
# by port/tools/make_charleston_layer.py from OpenStreetMap. The template's
# comment-only [layers] section is replaced by this one.
CHARLESTON_LAYER = "layers/charleston-downtown.gpkg"
CHARLESTON_LAYERS_APPEND = """
[layers]
# Read-only feature layers drawn over the charts; the menu offers one switch each.
files = "%s"
""" % CHARLESTON_LAYER


# Tampa Bay: the NOAA Florida exchange set, cut to the cells whose catalogue
# box touches the bay from Anna Maria to Clearwater. Band 1 is left out; its two
# Gulf-wide overview cells are 5 MB and add nothing below band 2's coverage.
ENC_FLORIDA = "testdata/enc-regions/FL/ENC_ROOT"
TAMPA_CELL_BOUNDS = (-82.90, 27.25, -82.35, 28.05)   # west, south, east, north
TAMPA_BOUNDS = "-82.85,27.2,-82.3,28.0"

TAMPA_ENC_INI = {
    "movingmap.min_course_speed_mps": "0.5",
    "routing.legs": '"rhumb"',
    "pippin.home_bounds": '"%s"' % TAMPA_BOUNDS,
    "points.seed": '"tampa.fvpoints"',
    "search.initial_text": '""',
}


def read_enc_catalog(path):
    """Each base cell's (relative path, west, south, east, north) from the
    CATD records of an S-57 CATALOG.031. Rows without a box are skipped."""
    with open(path, "rb") as f:
        data = f.read()
    cells = []
    pos = 0
    while pos + 24 <= len(data):
        length = int(data[pos:pos + 5])
        rec = data[pos:pos + length]
        pos += length
        base = int(rec[12:17])
        size_len, size_pos, size_tag = int(rec[20:21]), int(rec[21:22]), int(rec[23:24])
        entry = size_len + size_pos + size_tag
        directory = rec[24:base - 1]
        for i in range(0, len(directory), entry):
            tag = directory[i:i + size_tag]
            if tag != b"CATD":
                continue
            n = int(directory[i + size_tag:i + size_tag + size_len])
            at = int(directory[i + size_tag + size_len:i + entry])
            # RCNM, RCID and FILE are fixed-width and share the first unit;
            # IMPL is a fixed three characters in front of SLAT.
            units = rec[base + at:base + at + n].rstrip(b"\x1e").split(b"\x1f")
            name = units[0][12:].decode("ascii").replace("\\", "/")
            if not name.endswith(".000") or not units[3][3:].strip():
                continue
            south, west = float(units[3][3:]), float(units[4])
            north, east = float(units[5]), float(units[6])
            cells.append((name, west, south, east, north))
    return cells


def enc_cell_rows(fixture, bounds=None, min_band=1):
    """One row per base cell under `fixture`, staged as enc/<cell>/<cell>.000.

    With `bounds` (west, south, east, north), only the cells whose box in the
    fixture's CATALOG.031 overlaps it, at usage band `min_band` or above.
    """
    if bounds is not None:
        catalog = os.path.join(ROOT, fixture, "CATALOG.031")
        if not os.path.isfile(catalog):
            return []  # the set is not unpacked; staging says the region is empty
        rows = []
        for name, west, south, east, north in sorted(read_enc_catalog(catalog)):
            cell = os.path.basename(name)[:-4]
            if (int(cell[2]) < min_band or west >= bounds[2] or east <= bounds[0]
                    or south >= bounds[3] or north <= bounds[1]):
                continue
            rows.append(Item("%s/%s" % (fixture, name),
                             "enc/%s/%s.000" % (cell, cell),
                             "S-57 cell %s" % cell))
        return rows
    rows = []
    base = os.path.join(ROOT, fixture)
    for dirpath, _, files in sorted(os.walk(base)):
        for name in sorted(files):
            if name.endswith(".000"):
                rel = os.path.relpath(os.path.join(dirpath, name), ROOT)
                cell = name[:-4]
                rows.append(Item(rel, "enc/%s/%s" % (cell, name),
                                 "S-57 cell %s" % cell))
    return rows


class Region:
    """One pack's worth of data: its own rows, and its starter point set."""

    def __init__(self, rows, points_name, points):
        self.rows = rows
        self.points_name = points_name
        self.points = points


REGIONS = {
    "kiawah": Region(KIAWAH_ROWS, "Kiawah", None),   # None: POINTS below
    "atlanta": Region([
        Item("testdata/OSM/atlanta.mbtiles", "atlanta.mbtiles",
             "the map: tilemaker, peregrine profile, over the Atlanta cut"),
        Item("testdata/OSM/atlanta.fvroad", "atlanta.fvroad",
             "the road graph, built by fvgraph HONOURING access"),
        Item("port/Routing/rules/bike-weights-city.json",
             "bike-weights-city.json",
             "City Rules: the walk and cycle profiles for a city grid"),
        # The light sheet, osm-bike-style.json, is in COMMON.
        Item("port/Osm/styles/osm-bike-style-dark.json",
             "osm-bike-style-dark.json",
             "the look the Atlanta pippin.ini selects, for dark mode"),
        Item("testdata/%s" % ATLANTA_LAYER, ATLANTA_LAYER,
             "cafes, cut to the tile pack's bounds"),
        Item("port/apps/Pippin/pippin.ini", "pippin.ini",
             "the settings file, rewritten for Atlanta",
             transform=region_ini(ATLANTA_INI, ATLANTA_DROP + ["layers"],
                                  ATLANTA_LAYERS_APPEND)),
    ], "Atlanta", []),
    "charleston-enc": Region(
        [Item("%s/%s" % (ENC_FIXTURE, f), "s52/%s" % f,
              "S-52 presentation library / S-57 catalogue")
         for f in ENC_S52_FILES]
        + enc_cell_rows(ENC_FIXTURE)
        + [Item("testdata/kiawah_cycle.gpx", "kiawah_cycle.gpx",
                "the demo feed, inside the coastal cell's coverage",
                debug_only=True)]
        + [Item("testdata/%s" % CHARLESTON_LAYER, CHARLESTON_LAYER,
                "named places downtown, from OpenStreetMap "
                "(port/tools/make_charleston_layer.py)")]
        + [Item("port/apps/Pippin/pippin.ini", "pippin.ini",
                "the settings file, rewritten for Charleston ENC",
                transform=region_ini(CHARLESTON_ENC_INI,
                                     CHARLESTON_ENC_DROP + ["layers"],
                                     CHARLESTON_ENC_APPEND
                                     + CHARLESTON_LAYERS_APPEND))],
        "Charleston", []),
    "tampa-enc": Region(
        [Item("%s/%s" % (ENC_FIXTURE, f), "s52/%s" % f,
              "S-52 presentation library / S-57 catalogue")
         for f in ENC_S52_FILES]
        + enc_cell_rows(ENC_FLORIDA, TAMPA_CELL_BOUNDS, min_band=2)
        + [Item("port/apps/Pippin/pippin.ini", "pippin.ini",
                "the settings file, rewritten for Tampa Bay ENC",
                transform=region_ini(TAMPA_ENC_INI,
                                     CHARLESTON_ENC_DROP + ["movingmap.demo_track"],
                                     CHARLESTON_ENC_APPEND))],
        "Tampa Bay", []),
}

# Every seed name any region uses. A seed may be hand-edited and lives only in
# the pack, so switching regions or pruning a release pack never deletes one.
REGION_SEEDS = {"kiawah.fvpoints", "atlanta.fvpoints", "charleston.fvpoints",
                "tampa.fvpoints"}

# Where to find the font when `port/apps/Pippin/fonts/` is empty. That
# directory is git-ignored (it is 756 KB of binary, and this repo has been
# through one purge of committed binaries), so a fresh checkout has to source
# the face from somewhere — and every one of these is a copy already sitting
# on a normal development machine. Nothing here reaches the network: if none
# of them exists the script says what to download and stops.
FONT_SOURCES = [
    "/usr/local/lib/python3.9/site-packages/matplotlib/mpl-data/fonts/ttf",
    "/opt/homebrew/lib/python3*/site-packages/matplotlib/mpl-data/fonts/ttf",
    "/usr/share/fonts/truetype/dejavu",
    "/usr/local/share/fonts/dejavu",
]
FONT_FILES = ["DejaVuSans.ttf", "LICENSE_DEJAVU"]

# Settings keys whose value is a bundle-relative path into the pack. Checked
# after staging, which is what keeps pippin.ini and MANIFEST from drifting.
PATH_KEYS = ["pippin.mbtiles", "pippin.font", "osm.style", "osm.style_dark",
             "routing.graph", "routing.rules", "movingmap.demo_track",
             "points.seed", "tides.file"]

# The keys whose file only exists in a development pack. `pippin.ini` is one
# tracked file for both packs, so it names the demo track either way; under
# `--release` the file is deliberately absent and a dangling-path complaint
# would be the script objecting to what it was just told to do.
DEBUG_PATH_KEYS = ["movingmap.demo_track"]


# ---------------------------------------------------------------------------
# The point set
# ---------------------------------------------------------------------------
#
# Generated rather than copied, and the only item here that is. A `.fvpoints`
# document is a SQLite database, which is why the format was chosen, so
# Python's own sqlite3 writes it with no tool of ours and no C++ in the loop.
# Staging a binary out of `testdata/` instead would put a generated artifact
# in a manifest of real data and leave nobody anywhere to edit the set.
#
# The schema is written out here, which duplicates the authority in
# `port/fvkit/overlay/point_overlay.cpp`'s `kSchema`. That is tolerable
# because the reader is defensive by design, probing for each column and
# defaulting a missing one, so a schema that grows leaves this file writing a
# valid older document rather than a broken new one. If they disagree, the C++
# is right.
#
# The contact details are deliberately not real. These are real places on a
# real island, and real telephone numbers would mean a tap on a sample marker
# ringing a business that never asked to be in a demo file. The phones are in
# the reserved 555 range and the hosts are `.invalid`, reserved by RFC 2606
# and resolving nowhere, so they exercise the tap-to-dial and tap-to-open
# paths exactly.
POINTS_SCHEMA = """
CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT);
CREATE TABLE IF NOT EXISTS points(
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL DEFAULT '',
  lat REAL NOT NULL, lon REAL NOT NULL,
  shape TEXT NOT NULL DEFAULT 'circle',
  size_px REAL NOT NULL DEFAULT 9,
  color TEXT NOT NULL DEFAULT '#c82828',
  category TEXT NOT NULL DEFAULT '',
  elevation_ft REAL NOT NULL DEFAULT 0,
  remarks TEXT NOT NULL DEFAULT '',
  symbol_id INTEGER NOT NULL DEFAULT 0,
  phone TEXT NOT NULL DEFAULT '',
  url TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS symbols(
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL UNIQUE,
  format TEXT NOT NULL DEFAULT 'png',
  pixel_ratio REAL NOT NULL DEFAULT 1,
  pivot_x REAL, pivot_y REAL,
  image BLOB NOT NULL);
"""

# The embedded palette. `points.symbol_id` is a foreign key into the
# document's own `symbols` table, which holds each icon's PNG bytes as a blob,
# rather than a path into a directory. That is the point of schema 2: a
# `.fvpoints` file opens with its symbology on a machine that has never heard
# of the icon set it was authored against. So an icon enters a document by
# being read and embedded here, once, at staging time.
#
# The table is separate from `points` because many points share one symbol:
# two beaches are one row and two references, one decode and one cached tile.
#
# It is a palette rather than a projection of the points — a row nothing
# references is kept, saved and handed back — which lets the app's symbol
# picker offer a set the author assembled before any point wears it.
# Everything below the first blank line is in that category.
#
# Forty rather than all 216, because the whole maki set is 868 KB and the
# store copies the seed into Documents/ on the first launch, so every byte
# here is a byte on the phone twice. Forty is a picker somebody can scroll
# without a search field. Adding one is adding a line: the names are the maki
# file stems in `testdata/GeoSymbol/makiPng`, and an icon that is not there is
# skipped rather than fatal.
# A marker's full width in authored pixels, which `PPMap` turns into that many
# iOS points through the overlay's `symbol_dpi_scale`, so it is a physical
# size on any screen rather than a count of device pixels.
#
# It also sizes the icon, which is the thing to know before changing it. An
# embedded icon is stamped at `kIconFractionOfBadge` = 0.62 of the badge,
# pulled in that far so a diamond still reads as a diamond, so:
#
#     12 -> a  7.4-point glyph   maki's 32-px artwork does not resolve here
#     22 -> a 13.6-point glyph   legible, small
#     26 -> a 16.1-point glyph   about the size maki is drawn at on a web map
#
# It is also the target: `points.hit_tolerance` (22 points) is added to the
# marker's drawn half-width, so 12 gives a 28-point target and 26 gives 35.
MARKER_SIZE_PX = 18.0

ICON_DIR = "testdata/GeoSymbol/makiPng"
ICONS = [
    # The ones POINTS below actually wear.
    "bicycle", "beach", "golf", "picnic-site", "slipway", "danger",
    "drinking-water", "shop", "viewpoint",
    # And the rest of the starter palette, for the picker.
    "cafe", "restaurant", "fast-food", "bar", "ice-cream", "bakery",
    "grocery", "lodging", "parking", "toilet", "fuel", "bank",
    "hospital", "pharmacy", "veterinary", "police", "fire-station", "post",
    "park", "garden", "playground", "dog-park", "campsite", "swimming",
    "harbor", "ferry", "lighthouse", "water", "attraction", "information",
    "bus", "car", "marker", "star",
]

# name, lat, lon, shape, colour, category, remarks, phone, url, icon.
#
# The ICON is a name from `ICONS` above, or "" for a bare shape. It is a NAME
# and not an id because an id is a position in a list, and a list somebody
# reorders would silently re-skin every point in the file.
#
# INSIDE `pippin.home_bounds`, every one of them: a marker outside the pack's
# extent draws over an empty background, which reads as a bug rather than as
# a point somewhere else. The route's own two ends are here (the demo ride
# starts and finishes at them) because those are the two a rider actually
# navigates to, and a point that snaps a waypoint is the requirement's own
# example of what this set is for.
POINTS = [
    ("Beach Access 12", 32.5957369, -80.1097501, "diamond", "#c82828",
     "junction", "east end of the demo route", "", "", "beach"),
    ("Freshfields Village", 32.60710, -80.14820, "circle", "#8246a0",
     "services", "shops, coffee, and the only cash machine",
     "+1 843-555-0142", "https://freshfieldsvillage.com", "shop"),
    ("Beachwalker Park", +32.58778, -80.13069, "circle", "#1e8c46",
     "park", "public beach showers and a car park at the west end",
     "+1 843-555-0177", "https://www.ccprc.com/listing/kiawah-beachwalker-park/12/", "picnic-site"),
    ("The Ocean Course", +32.61203, -80.02327, "circle", "#1e8c46",
     "landmark", "", "+1 800-576-1570", "https://kiawahresort.com/golf/the-ocean-course/",
     "golf"),
    ("Retts Bluff", 32.61550, -80.08881, "square", "#1e8c46",
     "landing", "Boats must be registered with the Kiawah Island Community Association to use the launch facilities", "", "",
     "slipway"),
    ("Sandcatle", 32.6162, -80.1509, "circle", "#e1a01e",
     "club", "Property owners Beachclub", "", "https://kica.us/beach-cam/",
     "beach"),
    ("Night Heron Park", 32.6013, -80.0999, "circle", "#1e8c46",
     "park", "market / cafe / activities",
     "", "", "cafe"),
    ("Bike repair", +32.61851, -80.15235, "star", "#4a5a6e",
     "services", "rentals and repairs (includes pickup/delivery)",
     "843.768.1158", "https://www.islandbikeandsurf.com/bike-repairs.php", "bicycle"),
    ("Sandy Point", 32.6205, -80.1379, "cross", "#4a5a6e",
     "viewpoint", "turn here for the beach path", "", "", "viewpoint"),
]


def build_points_seed(pack, rel, regenerate=False, name="Kiawah",
                      points=None):
    """Write the pack's `.fvpoints` starter set. Returns the path, or None.

    None when a set is already there, which is the case that matters: the
    shipping starter points are HAND-AUTHORED. `POINTS` below is a generated
    stand-in — real places with reserved 555 numbers and `.invalid` hosts —
    and the set that goes to the store is that file opened in a SQLite editor
    and corrected: the actual telephone numbers, the real links, the names
    spelled the way the island spells them. Rewriting the pack's copy on
    every stage would throw that work away, silently, in the middle of a
    build somebody ran for an unrelated reason.

    SO AN EXISTING FILE WINS AND `--regen-points` IS THE WAY BACK. It is not
    the same safety the note here used to claim: the pack's copy is the one
    the app installs into `Documents/` on first launch, so it is not a user's
    edited document — but it IS a hand-edited SOURCE that lives nowhere else,
    because `Data/` is git-ignored. Keep a copy outside the pack if it
    matters, and `--regen-points` when the schema or `POINTS` moves.

    `name` is the document's title and `points` its rows (default `POINTS`);
    an empty list writes the palette alone.
    """
    if points is None:
        points = POINTS
    dst = os.path.join(pack, rel)
    os.makedirs(os.path.dirname(dst) or pack, exist_ok=True)
    if os.path.exists(dst):
        if not regenerate:
            return None
        os.remove(dst)
    db = sqlite3.connect(dst)
    try:
        db.executescript(POINTS_SCHEMA)
        db.execute("INSERT OR REPLACE INTO meta VALUES('schema_version','3')")
        db.execute("INSERT OR REPLACE INTO meta VALUES('name',?)",
                   (name,))

        # The palette FIRST, so the file is never — even mid-transaction — a
        # set of points referencing rows that are not there yet. `symbol_id`
        # is then looked up by NAME, so an icon missing from ICON_DIR leaves a
        # hole and the points that wanted it keep their shapes, rather than
        # shifting every icon after it onto the wrong points.
        ids = {}
        missing = []
        for icon_name in ICONS:
            path = os.path.join(ROOT, ICON_DIR, icon_name + ".png")
            try:
                with open(path, "rb") as f:
                    blob = f.read()
            except OSError:
                blob = b""
            if not blob:
                missing.append(icon_name)
                continue
            cur = db.execute(
                "INSERT INTO symbols(name, format, pixel_ratio, image)"
                " VALUES(?, 'png', 1, ?)",
                (icon_name, sqlite3.Binary(blob)))
            ids[icon_name] = cur.lastrowid
        if missing:
            print("  points: no artwork for %s (those points draw as shapes)"
                  % ", ".join(missing))

        for i, row in enumerate(points, start=1):
            (name, lat, lon, shape, color, category, remarks, phone, url,
             icon) = row
            db.execute(
                "INSERT INTO points(id, name, lat, lon, shape, size_px, color,"
                " category, elevation_ft, remarks, symbol_id, phone, url)"
                " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)",
                (i, name, lat, lon, shape, MARKER_SIZE_PX, color, category,
                 0.0, remarks, ids.get(icon, 0), phone, url))
        db.commit()
    finally:
        db.close()
    return dst


def check_sprite(pack, style_rel):
    """The style's own `sprite` is a path too, and nothing else checks it.

    A GL style names its icon sheet inside itself rather than in pippin.ini,
    so PATH_KEYS cannot see it, and OsmStyleEngine treats a DERIVED sprite
    base that will not open as a non-error — a style published without its
    sheet still draws, just with no icons. That is the right call for the
    engine and the wrong one for a pack: here it means the app comes up, the
    map draws, and the icons are simply absent, which is a bug that looks
    like a style choice. So the sheet gets the same teeth as the ini paths.

    Returns a list of missing pack-relative paths.
    """
    style_path = os.path.join(pack, style_rel)
    if not os.path.isfile(style_path):
        return []                       # PATH_KEYS already reported this one
    try:
        with open(style_path) as f:
            sprite = json.load(f).get("sprite", "")
    except (ValueError, OSError) as e:
        print("  UNREADABLE  %s (%s)" % (style_rel, e))
        return [style_rel]
    if not sprite:
        return []                       # a style with no icons is a fine style
    if sprite.startswith(("http://", "https://", "mapbox://")):
        # Pippin is offline by construction; the engine resolves these to
        # nothing and the icons go unresolved, silently.
        print("  REMOTE SPRITE  %s names %s, which nothing in Pippin fetches"
              % (style_rel, sprite))
        return [sprite]
    # GL's `sprite` is a URL without an extension, resolved relative to the
    # style file — which in the pack is the pack root.
    base = os.path.normpath(os.path.join(os.path.dirname(style_rel), sprite))
    missing = []
    for ext in (".png", ".json"):
        if not os.path.isfile(os.path.join(pack, base + ext)):
            print("  DANGLING    sprite %s (named by %s)" % (base + ext,
                                                             style_rel))
            missing.append(base + ext)
    if not missing:
        ids = 0
        try:
            with open(os.path.join(pack, base + ".json")) as f:
                ids = len(json.load(f))
        except (ValueError, OSError):
            pass
        print("  sprite sheet %s: %d icon(s)" % (base, ids))
    return missing


def check_tides(pack, values):
    """The tide table's station and span, and a warning as its end nears.

    Returns the pack-relative paths that fail, for the INCOMPLETE line.
    """
    rel = values.get("tides.file")
    path = os.path.join(pack, rel) if rel else None
    if not path or not os.path.isfile(path):
        return []  # the dangling-path check already said so
    with open(path) as f:
        doc = json.load(f)
    want = values.get("tides.station", "")
    got = doc.get("station", {}).get("id", "")
    if want and want != got:
        print("  TIDES       %s is station %s, pippin.ini says %s" % (rel, got, want))
        return [rel]
    until = datetime.datetime.fromtimestamp(doc["valid_until"], datetime.timezone.utc).date()
    left = (until - datetime.date.today()).days
    print("  %-22s %s, %d extremes, valid until %s (%d days)"
          % ("", doc["station"].get("name", got), len(doc["extremes"]), until, left))
    if left < 365:
        print("  TIDES       under a year left; refetch with port/tools/fetch_tides.py")
    return []


def prune_extras(pack, keep, dry_run):
    """Delete every file in `pack` whose pack-relative path is not in `keep`.

    Catches files a development pack picked up from outside the manifest,
    such as the demo tracks `port/tools/stage_demo_feed.py` copies in.
    With `dry_run`, reports them without deleting. Returns the extras found.
    """
    extras = []
    for dirpath, dirnames, filenames in os.walk(pack, topdown=False):
        for name in filenames:
            path = os.path.join(dirpath, name)
            rel = os.path.relpath(path, pack).replace(os.sep, "/")
            if rel in keep:
                continue
            extras.append(rel)
            if dry_run:
                print("  EXTRA       %s (not part of a release pack)" % rel)
            else:
                os.remove(path)
                print("  %-22s removed  (--release: not in the manifest)" % rel)
        if not dry_run and dirpath != pack and not os.listdir(dirpath):
            os.rmdir(dirpath)
    return extras


def read_ini_paths(ini_path):
    """The dotted key -> value map fv::Settings would build from this file."""
    cp = configparser.ConfigParser()
    # fv::Settings is case-preserving on values and takes quoted strings.
    cp.optionxform = str
    with open(ini_path) as f:
        cp.read_file(f)
    out = {}
    for section in cp.sections():
        for key, value in cp.items(section):
            out["%s.%s" % (section, key)] = value.strip().strip('"')
    return out


def fetch_font():
    """Put the label face in `fonts/` from a copy already on this machine.

    A no-op once the directory has one. This exists because the alternative
    is a session that stops to ask a human to download a font, which is what
    P1 did and what P2 had to finish.
    """
    dest = os.path.join(HERE, "fonts")
    if all(os.path.isfile(os.path.join(dest, f)) for f in FONT_FILES):
        return
    for pattern in FONT_SOURCES:
        for src_dir in sorted(glob.glob(pattern)):
            if not all(os.path.isfile(os.path.join(src_dir, f))
                       for f in FONT_FILES):
                continue
            os.makedirs(dest, exist_ok=True)
            for f in FONT_FILES:
                shutil.copy2(os.path.join(src_dir, f), os.path.join(dest, f))
            print("  fonts/               <- %s" % src_dir)
            return
    print("  no DejaVu Sans on this machine. Put DejaVuSans.ttf and its\n"
          "  licence in port/apps/Pippin/fonts/ (dejavu-fonts.github.io),\n"
          "  or point FONT_SOURCES at a copy.")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pack", default=os.path.join(HERE, "Data"),
                    help="where to stage (default port/apps/Pippin/Data)")
    ap.add_argument("--check", action="store_true",
                    help="verify an already-staged pack, copy nothing")
    # What ships is a smaller pack than what is developed against. The demo
    # ride is 407 KB of the 3 MB and is reachable only from a launch argument
    # a Release build does not read, since the probe screens and `-PPDemoFeed`
    # are `#if DEBUG`, so in a store build it is bytes on every phone for no
    # rider's benefit.
    ap.add_argument("--release", action="store_true",
                    help="leave out the development-only rows (the demo ride) "
                         "and delete any other file not in the manifest")
    ap.add_argument("--regen-points", action="store_true",
                    help="rewrite the region's .fvpoints from POINTS, "
                         "discarding a hand-edited set already in the pack")
    ap.add_argument("--region", choices=sorted(REGIONS), default="kiawah",
                    help="which area the pack covers (default kiawah)")
    args = ap.parse_args()

    region = REGIONS[args.region]
    own = {item.dst for item in region.rows}
    MANIFEST = [item for item in COMMON if item.dst not in own] + region.rows

    # Another region's copied rows are reproducible from testdata/ and would
    # only ride along in the bundle. Seeds are never removed: see REGION_SEEDS.
    if not args.check:
        for name, other in REGIONS.items():
            if name == args.region:
                continue
            for item in other.rows:
                stale = os.path.join(args.pack, item.dst)
                if item.dst not in own and os.path.isfile(stale):
                    os.remove(stale)
                    print("  %-22s removed  (belongs to %s)" % (item.dst, name))
                    # A cell's folder goes with its last file.
                    parent = os.path.dirname(stale)
                    while (os.path.abspath(parent) != os.path.abspath(args.pack)
                           and os.path.isdir(parent) and not os.listdir(parent)):
                        os.rmdir(parent)
                        parent = os.path.dirname(parent)

    if not args.check:
        fetch_font()

    missing = []
    staged = 0
    total_bytes = 0
    for item in MANIFEST:
        if item.debug_only and args.release:
            # Said out loud, and the removal is real: a pack staged without
            # `--release` earlier is still sitting there with the file in it.
            dst = os.path.join(args.pack, item.dst)
            if os.path.isfile(dst) and not args.check:
                os.remove(dst)
                print("  %-22s removed  (--release: %s)" % (item.dst, item.why))
            else:
                print("  %-22s skipped  (--release: %s)" % (item.dst, item.why))
            continue
        src = os.path.join(ROOT, item.src)
        dst = os.path.join(args.pack, item.dst)
        if not os.path.isfile(src):
            if args.check and os.path.isfile(dst):
                continue  # already staged from a source since moved away
            if item.required:
                missing.append(item.src)
            print("  MISSING%s  %s" % ("" if item.required else " (optional)",
                                       item.src))
            continue
        if not args.check:
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            if item.transform:
                item.transform(src, dst)
            else:
                shutil.copy2(src, dst)
        if not os.path.isfile(dst):
            missing.append(item.dst)
            print("  NOT STAGED  %s" % item.dst)
            continue
        size = os.path.getsize(dst)
        total_bytes += size
        staged += 1
        print("  %-22s %8.1f KB  %s" % (item.dst, size / 1024.0, item.why))

    # The teeth: every path pippin.ini names must be in the pack.
    ini = os.path.join(args.pack, "pippin.ini")
    if os.path.isfile(ini):
        values = read_ini_paths(ini)
        # The point set is GENERATED rather than copied, so it is built here
        # — after the manifest (which staged pippin.ini, where its name is)
        # and before the dangling-path check, which is what gives it teeth.
        seed_rel = values.get("points.seed")
        if seed_rel and not args.check:
            seed = build_points_seed(args.pack, seed_rel, args.regen_points,
                                     region.points_name, region.points)
            if seed is None:
                kept = os.path.join(args.pack, seed_rel)
                print("  %-22s %8.1f KB  %s" %
                      (seed_rel, os.path.getsize(kept) / 1024.0,
                       "the point set ALREADY IN THE PACK, kept "
                       "(--regen-points rewrites it)"))
            else:
                print("  %-22s %8.1f KB  %s" %
                      (seed_rel, os.path.getsize(seed) / 1024.0,
                       "the starter point set: %d places, %d embedded icons"
                       % (len(region.points if region.points is not None
                              else POINTS), len(ICONS))))
        for key in PATH_KEYS:
            if key in DEBUG_PATH_KEYS and args.release:
                continue
            rel = values.get(key)
            if not rel:
                print("  pippin.ini names no %s" % key)
                continue
            if not os.path.isfile(os.path.join(args.pack, rel)):
                print("  DANGLING    %s = %s (not in the pack)" % (key, rel))
                missing.append(rel)
        missing += check_tides(args.pack, values)
        for style_key in ("osm.style", "osm.style_dark"):
            style_rel = values.get(style_key)
            if style_rel:
                missing += check_sprite(args.pack, style_rel)
    else:
        missing.append("pippin.ini")

    if args.release:
        keep = {item.dst for item in MANIFEST if not item.debug_only}
        keep |= REGION_SEEDS
        if os.path.isfile(ini):
            keep.add(read_ini_paths(ini).get("points.seed", ""))
        extras = prune_extras(args.pack, keep, dry_run=args.check)
        # Under --check a leftover is reported as a failure rather than deleted.
        if args.check:
            missing += extras

    print("pippin: %s, %d file(s), %.1f MB in %s%s"
          % (args.region, staged, total_bytes / 1048576.0, args.pack,
             " (release pack)" if args.release else ""))
    if missing:
        print("pippin: INCOMPLETE — %s" % ", ".join(sorted(set(missing))))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
