#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.
#
# run_route_start_test.sh — when GPS mode replans a route from the rider's fix, on the mac.
#
#   $1  the Pippin source directory      $2  a directory to build in
set -e
SRC="$1"
WORK="$2/route_start"
rm -rf "$WORK"
mkdir -p "$WORK"
cp "$SRC/test/route_start_test.swift" "$WORK/main.swift"
cp "$SRC/Pippin/RouteStart.swift" "$WORK/RouteStart.swift"
xcrun swiftc -o "$WORK/route_start_test" "$WORK/main.swift" "$WORK/RouteStart.swift"
exec "$WORK/route_start_test"
