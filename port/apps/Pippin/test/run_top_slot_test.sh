#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.
#
# run_top_slot_test.sh — which control sits at the top of the map, on the mac.
#
#   $1  the Pippin source directory      $2  a directory to build in
set -e
SRC="$1"
WORK="$2/top_slot"
rm -rf "$WORK"
mkdir -p "$WORK"
cp "$SRC/test/top_slot_test.swift" "$WORK/main.swift"
cp "$SRC/Pippin/TopSlot.swift" "$WORK/TopSlot.swift"
xcrun swiftc -o "$WORK/top_slot_test" "$WORK/main.swift" "$WORK/TopSlot.swift"
exec "$WORK/top_slot_test"
