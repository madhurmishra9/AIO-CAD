#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The source of a release: this repository, and the source of every library that is built from source, at the
# versions used (the GPL and LGPL ask for it, and it outlives the places they come from). Filament comes as
# prebuilt libraries under the Apache licence and isn't in it. Building from it: README.md in the archive.
#
# Usage: tools/make_source_archive.sh OUT.tar.xz [REVISION]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck disable=SC1091
source "$ROOT/third_party/versions.env"
OUT="$1"; REV="${2:-HEAD}"
DEPS="${AIOCAD_DEPS:-$ROOT/.deps}"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
NAME="$(basename "$OUT" .tar.xz)"
TREE="$WORK/$NAME"

mkdir -p "$TREE/third_party/source"
git -C "$ROOT" archive "$REV" | tar -x -C "$TREE"
for lib in libdxfrw planegcs text_libs; do "$ROOT/tools/fetch_$lib.sh"; done
for lib in libdxfrw planegcs text; do cp -a "$DEPS/$lib" "$TREE/third_party/source/"; done
git clone -q --depth 1 --branch "$OCCT_TAG" "$OCCT_REPO" "$WORK/occt" 2>/dev/null
[[ "$(git -C "$WORK/occt" rev-parse HEAD)" == "$OCCT_COMMIT" ]] || { echo "OCCT isn't at $OCCT_COMMIT" >&2; exit 1; }
rm -rf "$WORK/occt/.git"
mv "$WORK/occt" "$TREE/third_party/source/occt"
cat > "$TREE/third_party/source/README.md" <<TXT
The libraries this release was built from: OCCT $OCCT_TAG (the patches in ../patches/occt are applied by
tools/build_occt.sh, not here), libdxfrw and PlaneGCS (both patched), Eigen, HarfBuzz and SheenBidi.

tools/build_occt.sh uses occt from here. To build without fetching the others, copy libdxfrw, planegcs and
text into .deps/ at the top of this archive.
TXT
tar -C "$WORK" --owner=0 --group=0 -cf - "$NAME" | xz -T0 -6 > "$OUT"
ls -lh "$OUT"
