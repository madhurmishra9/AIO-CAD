#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build LibreDWG's command-line tools (CI only, never shipped): dwg2dxf is an independent reader
# for the DWG files AIO-CAD writes, and the release's test data a corpus of third-party DWG files.
#
# Usage: tools/build_libredwg.sh
# Output: $DEPS/libredwg/bin (static) and $DEPS/libredwg/test-data. Needs a C compiler and make.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck disable=SC1091
source "$ROOT/third_party/versions.env"
DEPS="${AIOCAD_DEPS:-$ROOT/.deps}"
DEST="$DEPS/libredwg"
STAMP="$DEST/.aiocad-version"
if [[ -f "$STAMP" && "$(cat "$STAMP")" == "$LIBREDWG_VERSION" ]]; then
  echo "LibreDWG $LIBREDWG_VERSION present: $DEST"; exit 0
fi

WORK="$DEPS/.libredwg-build"
rm -rf "$WORK" "$DEST"; mkdir -p "$WORK/src" "$WORK/build"
TARBALL="$WORK/libredwg-$LIBREDWG_VERSION.tar.xz"
URL="https://ftp.gnu.org/gnu/libredwg/libredwg-$LIBREDWG_VERSION.tar.xz"
for i in 1 2 3 4; do
  curl -fsSL -o "$TARBALL" "$URL" && break
  [[ $i -eq 4 ]] && { echo "downloading $URL failed" >&2; exit 1; }
  sleep $((2 ** i))
done
GOT="$(sha256sum "$TARBALL" | cut -d' ' -f1)"
if [[ "$GOT" != "$LIBREDWG_SHA256" ]]; then
  echo "LibreDWG checksum mismatch: got $GOT, want $LIBREDWG_SHA256" >&2; exit 1
fi
tar -xJf "$TARBALL" -C "$WORK/src"
SRC="$WORK/src/libredwg-$LIBREDWG_VERSION"
(cd "$WORK/build" && "$SRC/configure" --prefix="$DEST" --disable-bindings --disable-shared --enable-static --enable-release CFLAGS=-O2 > configure.log 2>&1) \
  || { tail -40 "$WORK/build/configure.log" >&2; exit 1; }
make -C "$WORK/build" -j"$(nproc 2>/dev/null || echo 4)" > "$WORK/build.log" 2>&1 || { tail -40 "$WORK/build.log" >&2; exit 1; }
make -C "$WORK/build" install > /dev/null
cp -R "$SRC/test/test-data" "$DEST/test-data"
cp "$SRC/COPYING" "$DEST/COPYING"
echo "$LIBREDWG_VERSION" > "$STAMP"
rm -rf "$WORK"
echo "LibreDWG $LIBREDWG_VERSION: $DEST"
