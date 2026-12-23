#!/usr/bin/env python3
"""Builds Osprey's downtown Charleston feature layer from an OpenStreetMap extract.

Named places on the peninsula (food and drink, lodging, sights, services) become
one point table in a GeoPackage with a Peregrine rules style stored in
`layer_styles`. Areas such as a museum's building are reduced to a point on
their surface. stage_data.py stages the result into the Charleston ENC pack as
`layers/charleston-downtown.gpkg`.

Needs osmium and GDAL's ogr2ogr (with SpatiaLite) on PATH.

    python3 port/tools/make_charleston_layer.py \
        --pbf testdata/OSM/us-south-261129.osm.pbf \
        --out testdata/layers/charleston-downtown.gpkg
"""

import argparse
import json
import os
import sqlite3
import subprocess
import sys
import tempfile

# The peninsula from the Battery to the Crosstown, west, south, east, north.
BBOX = (-79.965, 32.765, -79.920, 32.810)
TABLE = "charleston_downtown"
TITLE = "Downtown Charleston"

# Category label -> {OSM key: [values]}. A place takes the first category it matches.
CATEGORIES = [
    ("Food & drink", {"amenity": ["restaurant", "cafe", "bar", "pub", "fast_food",
                                  "ice_cream", "biergarten"]}),
    ("Lodging", {"tourism": ["hotel", "guest_house", "hostel", "motel"]}),
    ("Sights", {"tourism": ["museum", "attraction", "gallery", "viewpoint"],
                "amenity": ["theatre", "place_of_worship"],
                "historic": ["fort", "monument", "building", "church", "ship", "yes"]}),
    ("Services", {"amenity": ["pharmacy", "hospital", "clinic", "fuel", "post_office",
                              "ferry_terminal", "toilets", "bank", "atm", "library",
                              "police"],
                  "tourism": ["information"]}),
]

# Marker fill per category, then the "Other" symbol.
COLORS = {"Food & drink": "#d9480f", "Lodging": "#7048e8", "Sights": "#1971c2",
          "Services": "#2b8a3e"}
OTHER_COLOR = "#868e96"


def tag_expr(key, columns):
    """SQL for one tag: a real column of the ogr layer, else read from other_tags."""
    if key in columns:
        return '"%s"' % key
    return "hstore_get_value(other_tags, '%s')" % key


def select_sql(layer, columns, geometry):
    """The ogr2ogr SQLite-dialect query turning one OSM layer into layer rows."""
    t = lambda k: tag_expr(k, columns)
    kind_cases, type_cases, where = [], [], []
    for label, keys in CATEGORIES:
        for key, values in keys.items():
            vals = ", ".join("'%s'" % v for v in values)
            cond = "%s IN (%s)" % (t(key), vals)
            kind_cases.append("WHEN %s THEN '%s'" % (cond, label.replace("'", "''")))
            type_cases.append("WHEN %s THEN %s" % (cond, t(key)))
            where.append(cond)
    address = ("trim(coalesce(%s || ' ', '') || coalesce(%s, ''))"
               % (t("addr:housenumber"), t("addr:street")))
    return (
        "SELECT name, CASE %s END AS kind, replace(CASE %s END, '_', ' ') AS type, "
        "%s AS cuisine, nullif(%s, '') AS address, coalesce(%s, %s) AS phone, "
        "coalesce(%s, %s) AS website, %s AS opening_hours, %s AS geom "
        "FROM %s WHERE name IS NOT NULL AND (%s)"
        % (" ".join(kind_cases), " ".join(type_cases), t("cuisine"), address,
           t("phone"), t("contact:phone"), t("website"), t("contact:website"),
           t("opening_hours"), geometry, layer, " OR ".join(where)))


def layer_columns(pbf, layer):
    """The attribute columns ogr's OSM driver gives `layer`."""
    out = subprocess.run(["ogrinfo", "-so", "-q", pbf, layer], check=True,
                         capture_output=True, text=True).stdout
    cols = set()
    for line in out.splitlines():
        if ": " in line and not line.startswith(" ") and "(" in line:
            cols.add(line.split(":", 1)[0].strip())
    return cols


def style_json():
    """A rules style: markers coloured by `kind`, names from street scale in."""
    match = ["match", ["get", "kind"]]
    for label, _ in CATEGORIES:
        match += [label, COLORS[label]]
    match.append(OTHER_COLOR)
    style = {
        "version": 8,
        "metadata": {"fv:renderer": "rules"},
        "sources": {"features": {"type": "geojson",
                                 "data": {"type": "FeatureCollection", "features": []}}},
        "layers": [
            {"id": "places", "type": "circle", "source": "features",
             "source-layer": "features",
             "paint": {"circle-radius": 4.5, "circle-color": match,
                       "circle-stroke-color": "#ffffff", "circle-stroke-width": 1.0}},
            # Downtown is dense: names at harbour scale overlap into a block.
            {"id": "names", "type": "symbol", "source": "features",
             "source-layer": "features", "minzoom": 16,
             "layout": {"text-field": ["get", "name"], "text-size": 11,
                        "text-anchor": "top", "text-offset": [0, 0.6]},
             "paint": {"text-color": "#212529", "text-halo-color": "#ffffff",
                       "text-halo-width": 1.5}},
        ],
    }
    return json.dumps(style, indent="\t")


def write_style(gpkg):
    """Stores the style and the layer's display name in the GeoPackage."""
    db = sqlite3.connect(gpkg)
    db.executescript(
        "CREATE TABLE IF NOT EXISTS layer_styles (id INTEGER PRIMARY KEY AUTOINCREMENT, "
        "f_table_catalog TEXT(256), f_table_schema TEXT(256), f_table_name TEXT(256), "
        "f_geometry_column TEXT(256), styleName TEXT(30), styleQML TEXT, styleSLD TEXT, "
        "useAsDefault BOOLEAN, description TEXT, owner TEXT(30), ui TEXT(30), "
        "update_time DATETIME DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')), fv_style TEXT);"
        "INSERT INTO gpkg_contents(table_name, data_type, identifier, last_change) "
        "  SELECT 'layer_styles', 'attributes', 'layer_styles', strftime('%Y-%m-%dT%H:%M:%fZ','now')"
        "  WHERE NOT EXISTS (SELECT 1 FROM gpkg_contents WHERE table_name = 'layer_styles');")
    geom = db.execute("SELECT column_name FROM gpkg_geometry_columns WHERE table_name = ?",
                      (TABLE,)).fetchone()[0]
    db.execute("DELETE FROM layer_styles WHERE f_table_name = ?", (TABLE,))
    db.execute("INSERT INTO layer_styles(f_table_catalog, f_table_schema, f_table_name, "
               "f_geometry_column, styleName, useAsDefault, description, fv_style) "
               "VALUES('', '', ?, ?, 'Peregrine', 0, 'Peregrine feature style', ?)",
               (TABLE, geom, style_json()))
    db.execute("UPDATE gpkg_contents SET identifier = ?, description = ? WHERE table_name = ?",
               (TITLE, "Named places from OpenStreetMap (ODbL)", TABLE))
    db.commit()
    count = db.execute('SELECT count(*) FROM "%s"' % TABLE).fetchone()[0]
    kinds = db.execute('SELECT kind, count(*) FROM "%s" GROUP BY kind ORDER BY 2 DESC'
                       % TABLE).fetchall()
    db.close()
    return count, kinds


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--pbf", required=True, help="an OSM extract covering downtown Charleston")
    ap.add_argument("--out", required=True, help="the GeoPackage to write (replaced)")
    args = ap.parse_args()

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    if os.path.exists(args.out):
        os.remove(args.out)
    with tempfile.TemporaryDirectory() as tmp:
        cut = os.path.join(tmp, "downtown.osm.pbf")
        subprocess.run(["osmium", "extract", "-b", ",".join(str(v) for v in BBOX),
                        "--strategy=complete_ways", "-O", "-o", cut, args.pbf], check=True)
        sources = [("points", "geometry"),
                   ("multipolygons", "ST_PointOnSurface(geometry)")]
        for i, (layer, geometry) in enumerate(sources):
            sql = select_sql(layer, layer_columns(cut, layer), geometry)
            cmd = ["ogr2ogr", "-f", "GPKG", args.out, cut, "-dialect", "SQLite",
                   "-sql", sql, "-nln", TABLE, "-nlt", "POINT"]
            cmd += ["-append"] if i > 0 else ["-lco", "GEOMETRY_NAME=geom", "-lco", "FID=fid"]
            subprocess.run(cmd, check=True)
    count, kinds = write_style(args.out)
    print("%s: %d places in %s" % (args.out, count, TABLE))
    for kind, n in kinds:
        print("  %-14s %d" % (kind, n))
    return 0


if __name__ == "__main__":
    sys.exit(main())
