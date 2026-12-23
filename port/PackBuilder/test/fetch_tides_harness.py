#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

"""Runs port/tools/fetch_tides.py against recorded NOAA responses.

Usage (from the repo root):

    python3 port/PackBuilder/test/fetch_tides_harness.py FIXTURES STATION YEARS OUT
            [--today YYYY-MM-DD] [--record] [--expect FILE]

FIXTURES holds index.json, which maps each request URL to the file holding its
response. Replay serves those files and fails on any other URL; --record makes
the real requests and saves them. The fetch date is --today (default
2026-12-10) and there is no sleep between requests. --expect compares OUT with
FILE and exits 1 when they differ. The PackBuilder tests compare their output
with the file this writes.
"""

import argparse
import datetime
import json
import os
import sys
import types

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import fetch_tides  # noqa: E402


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("fixtures")
    ap.add_argument("station")
    ap.add_argument("years")
    ap.add_argument("out")
    ap.add_argument("--today", default="2026-12-10")
    ap.add_argument("--record", action="store_true")
    ap.add_argument("--expect")
    args = ap.parse_args()

    index_path = os.path.join(args.fixtures, "index.json")
    index = {}
    if os.path.exists(index_path):
        with open(index_path) as f:
            index = json.load(f)
    real_get_json = fetch_tides.get_json

    def get_json(url):
        if args.record:
            doc = real_get_json(url)
            name = "response-%d.json" % len(index)
            for known, file in index.items():
                if known == url:
                    name = file
            with open(os.path.join(args.fixtures, name), "w") as f:
                json.dump(doc, f)
            index[url] = name
            return doc
        if url not in index:
            raise RuntimeError("no recorded response for " + url)
        with open(os.path.join(args.fixtures, index[url])) as f:
            doc = json.load(f)
        if "error" in doc:
            raise RuntimeError("%s: %s" % (url, doc["error"].get("message", doc["error"])))
        return doc

    today = datetime.date.fromisoformat(args.today)

    class FixedDate(datetime.date):
        @classmethod
        def today(cls):
            return today

    fetch_tides.get_json = get_json
    fetch_tides.time = types.SimpleNamespace(sleep=lambda s: None)
    fetch_tides.datetime = types.SimpleNamespace(
        date=FixedDate, datetime=datetime.datetime, timedelta=datetime.timedelta)
    sys.argv = ["fetch_tides.py", args.station, args.years, args.out]
    rc = fetch_tides.main()
    if args.record:
        with open(index_path, "w") as f:
            json.dump(index, f, indent=1, sort_keys=True)
            f.write("\n")
    if rc == 0 and args.expect:
        with open(args.out, "rb") as a, open(args.expect, "rb") as b:
            if a.read() != b.read():
                print("%s differs from %s" % (args.out, args.expect))
                return 1
    return rc


if __name__ == "__main__":
    sys.exit(main())
