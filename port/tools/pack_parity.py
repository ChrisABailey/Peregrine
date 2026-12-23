#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

"""Compare a pack built by fvpackbuild with the one stage_data.py stages.

    python3 port/tools/pack_parity.py                    # kiawah and atlanta
    python3 port/tools/pack_parity.py --region kiawah
    python3 port/tools/pack_parity.py --keep             # leave the two packs
    python3 port/tools/pack_parity.py --compare A B      # two existing packs

For each region, builds `port/apps/Pippin/packs/<region>.ppjob` with
fvpackbuild into one scratch folder and stages the same region with
`stage_data.py --release` into another, then lists every difference: files
present on one side only, files whose role in `pippin.ini` has a different
name, and files whose contents differ. `pippin.ini` is compared by parsed
value, SQLite files (`.mbtiles`, `.fvpoints`) by table contents, JSON by
value. Nothing outside the scratch folders is written; the exit status is
0 whenever both packs were made, whatever the differences.

The stage_data.py side is seeded with the region's `.fvpoints` from
`port/apps/Pippin/Data/` when one is there, because stage_data.py keeps an
existing point set rather than generating one, and the shipping pack is
staged that way.
"""

import argparse
import configparser
import json
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
PIPPIN = os.path.join(ROOT, "port", "apps", "Pippin")
DEFAULT_TOOL = os.path.join(ROOT, "build", "port", "PackBuilder", "fvpackbuild")
REGIONS = ["kiawah", "atlanta"]

# Settings keys whose value is a pack-relative file; files are paired by
# these before being paired by path, since the two tools name them differently.
PATH_KEYS = ["pippin.mbtiles", "pippin.font", "osm.style", "osm.style_dark",
             "routing.graph", "routing.rules", "movingmap.demo_track",
             "points.seed", "tides.file"]

LEFT, RIGHT = "fvpackbuild", "stage_data"


def read_ini(path):
    """The dotted key -> value map fv::Settings builds from an ini file."""
    cp = configparser.ConfigParser(interpolation=None)
    cp.optionxform = str
    with open(path) as f:
        cp.read_file(f)
    return {"%s.%s" % (s, k): v.strip().strip('"')
            for s in cp.sections() for k, v in cp.items(s)}


def list_files(pack):
    """Every file under `pack`, as sorted pack-relative paths with '/'."""
    out = []
    for dirpath, _, names in os.walk(pack):
        for name in names:
            if name == ".DS_Store":
                continue
            rel = os.path.relpath(os.path.join(dirpath, name), pack)
            out.append(rel.replace(os.sep, "/"))
    return sorted(out)


def pair_files(left, right):
    """Pairs files of two packs: by `pippin.ini` role first, then by path.

    Returns (pairs, left_only, right_only, renames), where `pairs` is a list
    of (left_rel, right_rel, role) and `renames` the pairs whose names differ.
    """
    lfiles, rfiles = set(list_files(left)), set(list_files(right))
    pairs, used_l, used_r = [], set(), set()
    li = os.path.join(left, "pippin.ini")
    ri = os.path.join(right, "pippin.ini")
    if os.path.isfile(li) and os.path.isfile(ri):
        lv, rv = read_ini(li), read_ini(ri)
        for key in PATH_KEYS:
            lrel, rrel = lv.get(key), rv.get(key)
            if lrel in lfiles and rrel in rfiles and \
                    lrel not in used_l and rrel not in used_r:
                pairs.append((lrel, rrel, key))
                used_l.add(lrel)
                used_r.add(rrel)
    for rel in sorted((lfiles - used_l) & (rfiles - used_r)):
        pairs.append((rel, rel, None))
        used_l.add(rel)
        used_r.add(rel)
    renames = [p for p in pairs if p[0] != p[1]]
    return (sorted(pairs), sorted(lfiles - used_l), sorted(rfiles - used_r),
            renames)


def same_bytes(a, b):
    if os.path.getsize(a) != os.path.getsize(b):
        return False
    with open(a, "rb") as fa, open(b, "rb") as fb:
        while True:
            ca, cb = fa.read(1 << 20), fb.read(1 << 20)
            if ca != cb:
                return False
            if not ca:
                return True


def is_sqlite(path):
    with open(path, "rb") as f:
        return f.read(16) == b"SQLite format 3\x00"


def sqlite_relations(db):
    """Table and view names, without SQLite's own bookkeeping tables."""
    rows = db.execute("SELECT name, type FROM sqlite_master"
                      " WHERE type IN ('table','view')"
                      " AND name NOT LIKE 'sqlite_%'").fetchall()
    return dict(rows)


def sqlite_rows(db, name):
    """A relation's rows as a sorted list, columns in name order."""
    cols = sorted(r[1] for r in db.execute('PRAGMA table_info("%s")' % name))
    sel = ", ".join('"%s"' % c for c in cols)
    rows = db.execute('SELECT %s FROM "%s"' % (sel, name)).fetchall()
    return cols, sorted(rows, key=repr)


def fvpoints_rows(db):
    """A `.fvpoints` document's points and palette, free of row numbering.

    Point ids are dropped and `symbol_id` is replaced by the symbol's name,
    so two documents holding the same places and icons compare equal however
    their rows were numbered.
    """
    names = dict(db.execute("SELECT id, name FROM symbols").fetchall())
    cols = sorted(r[1] for r in db.execute('PRAGMA table_info("points")')
                  if r[1] != "id")
    idx = cols.index("symbol_id") if "symbol_id" in cols else -1
    points = []
    for row in db.execute("SELECT %s FROM points" % ", ".join(cols)):
        row = list(row)
        if idx >= 0:
            row[idx] = names.get(row[idx], "") if row[idx] else ""
        points.append(tuple(row))
    scols = sorted(r[1] for r in db.execute('PRAGMA table_info("symbols")')
                   if r[1] != "id")
    symbols = db.execute("SELECT %s FROM symbols" % ", ".join(scols)).fetchall()
    return {"points": sorted(points, key=repr),
            "symbols": sorted(symbols, key=repr)}


def diff_rows(name, rows_a, rows_b, out):
    """Appends the differences between two sorted row lists to `out`.

    Small tables (64 rows or fewer) list each differing row; larger ones
    give counts.
    """
    if rows_a == rows_b:
        return
    sa, sb = set(rows_a), set(rows_b)
    only_a, only_b = sa - sb, sb - sa
    if len(rows_a) <= 64 and len(rows_b) <= 64:
        for r in sorted(only_a, key=repr):
            out.append("table %s row only in %s: %s" % (name, LEFT, short(r)))
        for r in sorted(only_b, key=repr):
            out.append("table %s row only in %s: %s" % (name, RIGHT, short(r)))
    else:
        out.append("table %s: %d rows vs %d; %d only in %s, %d only in %s"
                   % (name, len(rows_a), len(rows_b), len(only_a), LEFT,
                      len(only_b), RIGHT))
    if not only_a and not only_b:
        out.append("table %s: same rows, different duplicate counts" % name)


def diff_sqlite(a, b):
    """Differences between two SQLite files' contents, as text lines.

    An `.mbtiles` is compared through its `tiles` relation and `metadata`,
    so a table-versus-view layout difference alone does not count. A
    `.fvpoints` document is compared by place and icon name (fvpoints_rows).
    """
    out = []
    da, db_ = sqlite3.connect(a), sqlite3.connect(b)
    try:
        ra, rb = sqlite_relations(da), sqlite_relations(db_)
        if all(t in r for t in ("points", "symbols") for r in (ra, rb)):
            pa, pb = fvpoints_rows(da), fvpoints_rows(db_)
            for n in ("points", "symbols"):
                diff_rows(n, pa[n], pb[n], out)
            if not out and any(sqlite_rows(da, n) != sqlite_rows(db_, n)
                               for n in ("points", "symbols")):
                out.append("same places and palette; row ids numbered differently")
            names = [n for n in sorted(set(ra) & set(rb))
                     if n not in ("points", "symbols")]
        elif "tiles" in ra and "tiles" in rb and "metadata" in ra and "metadata" in rb:
            names = ["metadata", "tiles"]
        else:
            names = sorted(set(ra) | set(rb))
            for n in names:
                if n not in ra:
                    out.append("table %s only in %s" % (n, RIGHT))
                elif n not in rb:
                    out.append("table %s only in %s" % (n, LEFT))
            names = [n for n in names if n in ra and n in rb]
        for n in names:
            ca, rows_a = sqlite_rows(da, n)
            cb, rows_b = sqlite_rows(db_, n)
            if ca != cb:
                out.append("table %s columns differ: %s vs %s" %
                           (n, ",".join(ca), ",".join(cb)))
                continue
            diff_rows(n, rows_a, rows_b, out)
    finally:
        da.close()
        db_.close()
    return out


def short(row):
    """A row printed with blobs as their length, cut to one line."""
    parts = ["<%d bytes>" % len(v) if isinstance(v, bytes) else repr(v)
             for v in row]
    text = "(" + ", ".join(parts) + ")"
    return text if len(text) <= 160 else text[:157] + "..."


def same_value(a, b):
    """True when two ini values are equal, or are equal lists of numbers."""
    if a == b:
        return True
    try:
        na = [float(x) for x in a.split(",")]
        nb = [float(x) for x in b.split(",")]
    except ValueError:
        return False
    return na == nb


def diff_ini(a, b):
    va, vb = read_ini(a), read_ini(b)
    out = []
    for key in sorted(set(va) | set(vb)):
        if key not in vb:
            out.append("%s only in %s (= %s)" % (key, LEFT, va[key]))
        elif key not in va:
            out.append("%s only in %s (= %s)" % (key, RIGHT, vb[key]))
        elif not same_value(va[key], vb[key]):
            out.append("%s: %s vs %s" % (key, va[key] or '""', vb[key] or '""'))
    if not out:
        out.append("same values; comments or layout differ")
    return out


def diff_json(a, b):
    try:
        with open(a) as fa, open(b) as fb:
            ja, jb = json.load(fa), json.load(fb)
    except (ValueError, UnicodeDecodeError):
        return None
    if ja == jb:
        return ["same JSON value; bytes differ"]
    if isinstance(ja, dict) and isinstance(jb, dict):
        keys = sorted(k for k in set(ja) | set(jb) if ja.get(k) != jb.get(k))
        return ["JSON differs at top-level key(s): %s" % ", ".join(keys[:12])
                + (" ..." if len(keys) > 12 else "")]
    return ["JSON value differs"]


def diff_file(a, b, rel):
    """Lines describing how two files differ; empty when byte-identical."""
    if same_bytes(a, b):
        return []
    size = "%d vs %d bytes" % (os.path.getsize(a), os.path.getsize(b))
    if rel.endswith(".ini"):
        return diff_ini(a, b)
    if is_sqlite(a) and is_sqlite(b):
        lines = diff_sqlite(a, b)
        return lines or ["same SQLite contents; file bytes differ (%s)" % size]
    if rel.endswith(".json"):
        lines = diff_json(a, b)
        if lines:
            return lines
    return ["bytes differ (%s)" % size]


def compare_packs(left, right):
    """Every difference between two pack folders, as (subject, detail) tuples."""
    diffs = []
    pairs, left_only, right_only, renames = pair_files(left, right)
    for rel in left_only:
        diffs.append((rel, "only in %s" % LEFT))
    for rel in right_only:
        diffs.append((rel, "only in %s" % RIGHT))
    for lrel, rrel, key in renames:
        diffs.append(("%s / %s" % (lrel, rrel),
                      "%s names it %s in %s, %s in %s"
                      % (key, lrel, LEFT, rrel, RIGHT)))
    for lrel, rrel, _ in pairs:
        subject = lrel if lrel == rrel else "%s / %s" % (lrel, rrel)
        for line in diff_file(os.path.join(left, lrel),
                              os.path.join(right, rrel), lrel):
            diffs.append((subject, line))
    return diffs, len(pairs)


def build_with_tool(tool, region, out):
    job = os.path.join(PIPPIN, "packs", region + ".ppjob")
    r = subprocess.run([tool, "build", job, "--out", out],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError("fvpackbuild failed for %s:\n%s" % (region, r.stderr))


def stage_with_script(region, out, seed_dir):
    os.makedirs(out, exist_ok=True)
    seed = os.path.join(seed_dir, region + ".fvpoints") if seed_dir else None
    if seed and os.path.isfile(seed):
        shutil.copy2(seed, os.path.join(out, region + ".fvpoints"))
    r = subprocess.run([sys.executable, os.path.join(PIPPIN, "stage_data.py"),
                        "--pack", out, "--region", region, "--release"],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError("stage_data.py failed for %s:\n%s%s"
                           % (region, r.stdout, r.stderr))


def report(title, diffs, paired):
    print("== %s: %d file(s) paired, %d difference(s)" % (title, paired, len(diffs)))
    for subject, detail in diffs:
        print("  %-34s %s" % (subject, detail))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--region", action="append", choices=REGIONS,
                    help="region to check (repeatable; default all)")
    ap.add_argument("--fvpackbuild", default=DEFAULT_TOOL,
                    help="the fvpackbuild binary (default the build/ tree's)")
    ap.add_argument("--seed-from", default=os.path.join(PIPPIN, "Data"),
                    help="folder holding the hand-edited <region>.fvpoints "
                         "stage_data.py keeps (default port/apps/Pippin/Data)")
    ap.add_argument("--work", help="scratch folder (default a new temp folder)")
    ap.add_argument("--keep", action="store_true",
                    help="leave the scratch folder and print where it is")
    ap.add_argument("--compare", nargs=2, metavar=("BUILDER_PACK", "STAGED_PACK"),
                    help="compare two existing pack folders and build nothing")
    args = ap.parse_args(argv)

    if args.compare:
        diffs, paired = compare_packs(*args.compare)
        report("%s vs %s" % tuple(args.compare), diffs, paired)
        return 0

    if not os.path.isfile(args.fvpackbuild):
        print("pack_parity: no fvpackbuild at %s; build target fvpackbuild"
              % args.fvpackbuild, file=sys.stderr)
        return 2
    work = args.work or tempfile.mkdtemp(prefix="pack_parity_")
    try:
        for region in args.region or REGIONS:
            left = os.path.join(work, region, LEFT)
            right = os.path.join(work, region, RIGHT)
            for d in (left, right):
                if os.path.isdir(d):
                    shutil.rmtree(d)
            try:
                build_with_tool(args.fvpackbuild, region, left)
                stage_with_script(region, right, args.seed_from)
            except RuntimeError as e:
                print("pack_parity: %s" % e, file=sys.stderr)
                return 2
            diffs, paired = compare_packs(left, right)
            report(region, diffs, paired)
    finally:
        if args.keep or args.work:
            print("pack_parity: packs left in %s" % work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
