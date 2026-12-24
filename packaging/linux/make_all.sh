#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes the Linux packages from a built bundle: an archive, an AppImage, and, with --flatpak, a Flatpak bundle
# (that needs flatpak-builder and the flathub remote).
#
# Usage: packaging/linux/make_all.sh [--flatpak] BUNDLE OUTDIR VERSION
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; ROOT="$(cd "$HERE/../.." && pwd)"
ID=io.github.madhurmishra9.aiocad
FLATPAK=0; if [[ "$1" == --flatpak ]]; then FLATPAK=1; shift; fi
BUNDLE="$1"; mkdir -p "$2"; OUT="$(cd "$2" && pwd)"; VERSION="$3"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT

"$HERE/make_appimage.sh" "$BUNDLE" "$OUT/aio-cad-$VERSION-linux-x64.AppImage"

# The archive has what install.sh needs, so that it can be installed from there:
#   packaging/linux/install.sh bundle ~/.local
TREE="$WORK/aio-cad-$VERSION"
mkdir -p "$TREE/packaging" "$TREE/third_party"
cp -a "$BUNDLE" "$TREE/bundle"
cp -a "$HERE" "$TREE/packaging/linux"
cp "$ROOT/LICENSE" "$TREE/"
cp "$ROOT/third_party/LICENSES.md" "$TREE/third_party/"
tar -C "$WORK" --owner=0 --group=0 -czf "$OUT/aio-cad-$VERSION-linux-x64.tar.gz" "aio-cad-$VERSION"

if [[ $FLATPAK == 1 ]]; then
  cp "$HERE/$ID.yml" "$WORK/"
  cp "$OUT/aio-cad-$VERSION-linux-x64.tar.gz" "$WORK/aio-cad-linux-x64.tar.gz"
  (cd "$WORK" && flatpak-builder --user --install-deps-from=flathub --disable-rofiles-fuse --force-clean \
    --state-dir="$WORK/state" --repo="$WORK/repo" build "$ID.yml")
  flatpak build-bundle "$WORK/repo" "$OUT/aio-cad-$VERSION-linux-x64.flatpak" "$ID" \
    --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo
fi
ls -lh "$OUT"
