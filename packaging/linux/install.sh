#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Lays a built Linux bundle out as a package has it: the app in lib/aio-cad, a link in bin, and what the
# desktop needs to show it and to open files with it.
#
# Usage: packaging/linux/install.sh BUNDLE PREFIX     (e.g. app/build/linux/x64/release/bundle /app)
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ID=io.github.madhurmishra9.aiocad
BUNDLE="$1"; PREFIX="$2"

if [[ -e "$BUNDLE/data/flutter_assets/kernel_blob.bin" ]]; then
  echo "$BUNDLE holds leftovers of a debug build: run 'flutter clean' and build the release again" >&2
  exit 1
fi

# What the app takes from this computer instead of from the bundle would be missing on others. (Ubuntu's libc++
# has no library path of its own, so it finds libunwind only through the app's: app/linux/CMakeLists.txt.)
strays="$(ldd "$BUNDLE/aio_cad" | grep -E 'libc\+\+|libunwind|libTK|libaiocad|libflutter|not found' |
  grep -vF "=> $(readlink -f "$BUNDLE")/" || true)"
if [[ -n "$strays" ]]; then
  echo "these don't come from the bundle:" >&2; echo "$strays" >&2
  exit 1
fi

mkdir -p "$PREFIX/lib/aio-cad" "$PREFIX/bin"
cp -a "$BUNDLE/." "$PREFIX/lib/aio-cad/"
rm -f "$PREFIX/lib/aio-cad/lib/libdartjni.so"   # a package's Android part; nothing loads it here
ln -sf ../lib/aio-cad/aio_cad "$PREFIX/bin/aio_cad"
install -Dm644 "$HERE/$ID.desktop" "$PREFIX/share/applications/$ID.desktop"
install -Dm644 "$HERE/$ID.metainfo.xml" "$PREFIX/share/metainfo/$ID.metainfo.xml"
install -Dm644 "$HERE/$ID.xml" "$PREFIX/share/mime/packages/$ID.xml"
install -Dm644 "$HERE/../../LICENSE" "$PREFIX/share/licenses/$ID/LICENSE"
install -Dm644 "$HERE/../../third_party/LICENSES.md" "$PREFIX/share/licenses/$ID/THIRD_PARTY.md"
for png in "$HERE"/icons/*.png; do
  size="$(basename "$png" .png)"
  install -Dm644 "$png" "$PREFIX/share/icons/hicolor/${size}x${size}/apps/$ID.png"
done
install -Dm644 "$HERE/icons/scalable.svg" "$PREFIX/share/icons/hicolor/scalable/apps/$ID.svg"
