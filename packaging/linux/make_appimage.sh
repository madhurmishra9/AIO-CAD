#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes an AppImage from a built Linux bundle. It needs mksquashfs; the small program at its start
# (AppImage's type 2 runtime, MIT) is fetched at a pinned version.
#
# Usage: packaging/linux/make_appimage.sh BUNDLE OUT.AppImage
# The computer it runs on needs GTK 3 and glibc 2.38 or later, as Ubuntu 24.04 and Fedora 39 have.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; ROOT="$HERE/../.."
# shellcheck disable=SC1091
source "$ROOT/third_party/versions.env"
ID=io.github.madhurmishra9.aiocad
BUNDLE="$1"; OUT="$2"
DEPS="${AIOCAD_DEPS:-$ROOT/.deps}"
RUNTIME="$DEPS/appimage-runtime-$APPIMAGE_RUNTIME_VERSION"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT

if [[ ! -f "$RUNTIME" ]]; then
  mkdir -p "$DEPS"
  curl -fsSL --retry 4 -o "$WORK/runtime" \
    "https://github.com/AppImage/type2-runtime/releases/download/$APPIMAGE_RUNTIME_VERSION/runtime-x86_64"
  echo "$APPIMAGE_RUNTIME_SHA256  $WORK/runtime" | sha256sum -c --quiet
  mv "$WORK/runtime" "$RUNTIME"
fi

DIR="$WORK/AppDir"
"$HERE/install.sh" "$BUNDLE" "$DIR/usr"
ln -s "usr/share/applications/$ID.desktop" "$DIR/$ID.desktop"
ln -s "usr/share/icons/hicolor/256x256/apps/$ID.png" "$DIR/$ID.png"
ln -s "$ID.png" "$DIR/.DirIcon"
cat > "$DIR/AppRun" <<'RUN'
#!/bin/sh
exec "$(dirname "$(readlink -f "$0")")/usr/lib/aio-cad/aio_cad" "$@"
RUN
chmod +x "$DIR/AppRun"
mksquashfs "$DIR" "$WORK/image" -root-owned -noappend -no-xattrs -comp zstd -Xcompression-level 19 -b 1M -quiet
cat "$RUNTIME" "$WORK/image" > "$OUT"
chmod +x "$OUT"
ls -lh "$OUT"
