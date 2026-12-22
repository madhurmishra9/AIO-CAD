#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Download and unpack the pinned prebuilt Filament release for a target (ADR-006, ADR-010).
#
# Usage: tools/fetch_filament.sh --target <linux|android|macos|ios|windows> [--print-sha]
# Output: $DEPS/filament-<pkg>/filament/{include,lib,bin}
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck disable=SC1091
source "$ROOT/third_party/versions.env"
DEPS="${AIOCAD_DEPS:-$ROOT/.deps}"
TARGET=""; PRINT=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --target) TARGET="$2"; shift 2 ;;
    --print-sha) PRINT=1; shift ;;
    -h|--help) sed -n '2,6p' "$0"; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done
case "$TARGET" in
  linux) PKG=linux; SHA="$FILAMENT_SHA256_LINUX" ;;
  android|android-*) PKG=android-native; SHA="$FILAMENT_SHA256_ANDROID" ;;
  macos) PKG=mac; SHA="$FILAMENT_SHA256_MAC" ;;
  ios|iossim) PKG=ios; SHA="$FILAMENT_SHA256_IOS" ;;
  windows) PKG=windows; SHA="$FILAMENT_SHA256_WINDOWS" ;;
  *) echo "--target required (linux|android|macos|ios|windows)" >&2; exit 2 ;;
esac

DEST="$DEPS/filament-$PKG"
STAMP="$DEST/.aiocad-version"
if [[ -f "$STAMP" && "$(cat "$STAMP")" == "$FILAMENT_VERSION" ]]; then
  echo "Filament $FILAMENT_VERSION ($PKG) present: $DEST"; exit 0
fi

mkdir -p "$DEPS"
TGZ="$DEPS/filament-v$FILAMENT_VERSION-$PKG.tgz"
URL="https://github.com/google/filament/releases/download/v$FILAMENT_VERSION/filament-v$FILAMENT_VERSION-$PKG.tgz"
[[ -f "$TGZ" ]] || curl -fsSL --retry 4 -o "$TGZ.part" "$URL"
[[ -f "$TGZ.part" ]] && mv "$TGZ.part" "$TGZ"

if command -v sha256sum >/dev/null; then GOT="$(sha256sum "$TGZ" | cut -d' ' -f1)"; else GOT="$(shasum -a 256 "$TGZ" | cut -d' ' -f1)"; fi
if [[ $PRINT -eq 1 ]]; then echo "$PKG sha256: $GOT"; fi
if [[ -n "$SHA" && "$GOT" != "$SHA" ]]; then
  echo "checksum mismatch for $TGZ: got $GOT, expected $SHA" >&2; rm -f "$TGZ"; exit 1
fi
if [[ -z "$SHA" ]]; then
  echo "WARNING: no pinned sha256 for $PKG in third_party/versions.env (got $GOT). Pin it." >&2
fi

rm -rf "$DEST"; mkdir -p "$DEST"
tar xzf "$TGZ" -C "$DEST"
# Most packages unpack into filament/; the Windows one unpacks flat. Normalise to filament/.
if [[ ! -d "$DEST/filament" ]]; then
  mkdir "$DEST/filament.tmp"
  find "$DEST" -mindepth 1 -maxdepth 1 ! -name filament.tmp -exec mv {} "$DEST/filament.tmp/" \;
  mv "$DEST/filament.tmp" "$DEST/filament"
fi
[[ -f "$DEST/filament/include/filament/Engine.h" ]] || { echo "unexpected Filament package layout in $TGZ" >&2; exit 1; }
echo "$FILAMENT_VERSION" > "$STAMP"
echo "Filament $FILAMENT_VERSION ($PKG) unpacked: $DEST"
