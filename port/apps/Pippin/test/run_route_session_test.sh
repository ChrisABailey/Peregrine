#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.
#
# run_route_session_test.sh — when the route tool plans and what Cancel does, on the mac.
#
#   $1  the Pippin source directory      $2  a directory to build in
set -e
SRC="$1"
WORK="$2/route_session"
rm -rf "$WORK"
mkdir -p "$WORK"
cp "$SRC/test/route_session_test.swift" "$WORK/main.swift"
cp "$SRC/Pippin/RouteSession.swift" "$WORK/RouteSession.swift"
xcrun swiftc -o "$WORK/route_session_test" "$WORK/main.swift" "$WORK/RouteSession.swift"
exec "$WORK/route_session_test"
