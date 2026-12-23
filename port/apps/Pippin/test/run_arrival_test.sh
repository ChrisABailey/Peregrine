#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.
#
# run_arrival_test.sh — the arrival banner and the clear of the arrived route, on the mac.
#
#   $1  the Pippin source directory      $2  a directory to build in
set -e
SRC="$1"
WORK="$2/arrival"
rm -rf "$WORK"
mkdir -p "$WORK"
cp "$SRC/test/arrival_test.swift" "$WORK/main.swift"
cp "$SRC/Pippin/Arrival.swift" "$WORK/Arrival.swift"
xcrun swiftc -o "$WORK/arrival_test" "$WORK/main.swift" "$WORK/Arrival.swift"
exec "$WORK/arrival_test"
