# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

"""Tests for port/tools/pack_parity.py's comparison of two pack folders.

Each test builds two small synthetic packs, changes one side on purpose
and checks that the change, and only it, is listed.
"""

import json
import os
import shutil
import sqlite3
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "tools"))
import pack_parity  # noqa: E402

INI = """[pippin]
mbtiles = "area.mbtiles"
home_bounds = "-80.17,32.55,-79.97,32.67"
[osm]
style = "style.json"
[points]
seed = "area.fvpoints"
"""


def write_mbtiles(path, tiles, name="Area"):
    db = sqlite3.connect(path)
    db.executescript("CREATE TABLE metadata(name TEXT, value TEXT);"
                     "CREATE TABLE tiles(zoom_level INTEGER, tile_column INTEGER,"
                     " tile_row INTEGER, tile_data BLOB);")
    db.execute("INSERT INTO metadata VALUES('name', ?)", (name,))
    db.executemany("INSERT INTO tiles VALUES(?,?,?,?)", tiles)
    db.commit()
    db.close()


def write_fvpoints(path, points, symbols):
    """`points` are (id, name, symbol_id); `symbols` are (id, name)."""
    db = sqlite3.connect(path)
    db.executescript("CREATE TABLE points(id INTEGER PRIMARY KEY, name TEXT,"
                     " symbol_id INTEGER);"
                     "CREATE TABLE symbols(id INTEGER PRIMARY KEY, name TEXT,"
                     " image BLOB);")
    db.executemany("INSERT INTO points VALUES(?,?,?)", points)
    db.executemany("INSERT INTO symbols VALUES(?,?,?)",
                   [(i, n, n.encode()) for i, n in symbols])
    db.commit()
    db.close()


TILES = [(z, x, 0, b"tile%d%d" % (z, x)) for z in range(3) for x in range(3)]


def make_pack(root, ini=INI):
    os.makedirs(root)
    with open(os.path.join(root, "pippin.ini"), "w") as f:
        f.write(ini)
    with open(os.path.join(root, "style.json"), "w") as f:
        json.dump({"version": 8, "layers": []}, f)
    write_mbtiles(os.path.join(root, "area.mbtiles"), TILES)
    write_fvpoints(os.path.join(root, "area.fvpoints"),
                   [(1, "Beach", 1), (2, "Shop", 2)], [(1, "beach"), (2, "shop")])
    with open(os.path.join(root, "area.fvroad"), "wb") as f:
        f.write(b"graph")


class PackParityTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="pack_parity_test_")
        self.a = os.path.join(self.dir, "a")
        self.b = os.path.join(self.dir, "b")
        make_pack(self.a)
        make_pack(self.b)

    def tearDown(self):
        shutil.rmtree(self.dir)

    def diffs(self):
        return pack_parity.compare_packs(self.a, self.b)[0]

    def test_identical_packs_have_no_differences(self):
        self.assertEqual(self.diffs(), [])

    def test_file_on_one_side_is_listed(self):
        with open(os.path.join(self.a, "pack.json"), "w") as f:
            f.write("{}")
        self.assertEqual(self.diffs(), [("pack.json", "only in fvpackbuild")])

    def test_ini_value_change_is_listed_and_number_format_is_not(self):
        ini = INI.replace('"-80.17,32.55,-79.97,32.67"',
                          '"-80.170000,32.550000,-79.970000,32.670000"')
        ini += "[wind]\nlat = 32.61\n"
        with open(os.path.join(self.b, "pippin.ini"), "w") as f:
            f.write(ini)
        self.assertEqual(self.diffs(),
                         [("pippin.ini", "wind.lat only in stage_data (= 32.61)")])

    def test_files_are_paired_by_ini_role(self):
        os.rename(os.path.join(self.b, "style.json"),
                  os.path.join(self.b, "area-style.json"))
        with open(os.path.join(self.b, "pippin.ini"), "w") as f:
            f.write(INI.replace('"style.json"', '"area-style.json"'))
        d = self.diffs()
        self.assertIn(("style.json / area-style.json",
                       "osm.style names it style.json in fvpackbuild, "
                       "area-style.json in stage_data"), d)
        self.assertIn(("pippin.ini", "osm.style: style.json vs area-style.json"), d)
        self.assertEqual(len(d), 2)

    def test_changed_tile_and_metadata_are_listed(self):
        tiles = list(TILES)
        tiles[4] = tiles[4][:3] + (b"changed",)
        path = os.path.join(self.b, "area.mbtiles")
        os.remove(path)
        write_mbtiles(path, tiles, name="Other")
        d = self.diffs()
        self.assertIn(("area.mbtiles",
                       "table metadata row only in stage_data: ('name', 'Other')"), d)
        self.assertTrue(any(s == "area.mbtiles" and "tiles row only in stage_data: (1, <7 bytes>, 0, 1)"
                            in t for s, t in d), d)

    def test_renumbered_points_count_as_numbering_only(self):
        path = os.path.join(self.b, "area.fvpoints")
        os.remove(path)
        write_fvpoints(path, [(7, "Shop", 4), (8, "Beach", 3)],
                       [(3, "beach"), (4, "shop")])
        self.assertEqual(self.diffs(), [
            ("area.fvpoints", "same places and palette; row ids numbered differently")])

    def test_changed_point_is_listed_by_icon_name(self):
        path = os.path.join(self.b, "area.fvpoints")
        os.remove(path)
        write_fvpoints(path, [(1, "Beach", 2), (2, "Shop", 2)],
                       [(1, "beach"), (2, "shop")])
        d = self.diffs()
        self.assertIn(("area.fvpoints",
                       "table points row only in stage_data: ('Beach', 'shop')"), d)

    def test_json_same_value_other_bytes(self):
        with open(os.path.join(self.b, "style.json"), "w") as f:
            f.write('{"layers": [], "version": 8}\n')
        self.assertEqual(self.diffs(),
                         [("style.json", "same JSON value; bytes differ")])

    def test_binary_change_is_listed(self):
        with open(os.path.join(self.b, "area.fvroad"), "wb") as f:
            f.write(b"graph2")
        self.assertEqual(self.diffs(),
                         [("area.fvroad", "bytes differ (5 vs 6 bytes)")])


if __name__ == "__main__":
    unittest.main()
