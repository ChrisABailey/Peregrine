#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.
#
# run_start_ring_test.sh — when the GPS button wears the start ring and pulses, on the mac.
#
#   $1  the Pippin source directory      $2  a directory to build in
set -e
SRC="$1"
WORK="$2/start_ring"
rm -rf "$WORK"
mkdir -p "$WORK"
cp "$SRC/test/start_ring_test.swift" "$WORK/main.swift"
cp "$SRC/Pippin/StartRing.swift" "$WORK/StartRing.swift"
xcrun swiftc -o "$WORK/start_ring_test" "$WORK/main.swift" "$WORK/StartRing.swift"
exec "$WORK/start_ring_test"
