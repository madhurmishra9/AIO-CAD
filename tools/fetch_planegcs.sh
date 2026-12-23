#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Fetch PlaneGCS (FreeCAD's 2D constraint solver) and Eigen's headers at pinned commits, and apply
# third_party/patches/planegcs (ADR-008).
#
# Usage: tools/fetch_planegcs.sh [--print-sha]
# Output: $DEPS/planegcs/{planegcs,eigen,LICENSE-*}, checked against PLANEGCS_SHA256: the SHA-256 of
# every fetched file's path and content, sorted by path, before patching.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck disable=SC1091
source "$ROOT/third_party/versions.env"
DEPS="${AIOCAD_DEPS:-$ROOT/.deps}"
PRINT=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --print-sha) PRINT=1; shift ;;
    -h|--help) sed -n '2,8p' "$0"; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

DEST="$DEPS/planegcs"
STAMP="$DEST/.aiocad-version"
VERSION="$PLANEGCS_FREECAD_COMMIT+$EIGEN_COMMIT+$PLANEGCS_PATCH"
if [[ $PRINT -eq 0 && -f "$STAMP" && "$(cat "$STAMP")" == "$VERSION" ]]; then
  echo "PlaneGCS (FreeCAD ${PLANEGCS_FREECAD_COMMIT:0:12}) present: $DEST"; exit 0
fi

sha() { if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }
# One digest for a tree: the sorted file list, then every file's content in that order.
tree_sha() {
  (cd "$1" && find . -type f -print | LC_ALL=C sort > "$WORK/list" && cat "$WORK/list" \
    && tr '\n' '\0' < "$WORK/list" | xargs -0 cat) | sha | cut -d' ' -f1
}

mkdir -p "$DEPS"
WORK="$DEPS/.planegcs-fetch"
NEW="$DEPS/.planegcs-new"
rm -rf "$WORK" "$NEW"; mkdir -p "$WORK" "$NEW"

# fetch NAME REPO COMMIT PATTERN...: a sparse checkout of one commit in $WORK/NAME.
fetch() {
  local dir="$WORK/$1" repo="$2" commit="$3"; shift 3
  mkdir -p "$dir"
  git -C "$dir" init -q
  git -C "$dir" remote add origin "$repo"
  git -C "$dir" config core.sparseCheckout true
  # Keep the bytes as committed (Windows runners default to autocrlf), so the tree hash matches.
  git -C "$dir" config core.autocrlf false
  git -C "$dir" config core.eol lf
  printf '%s\n' "$@" > "$dir/.git/info/sparse-checkout"
  local i
  for i in 1 2 3 4; do
    git -C "$dir" fetch -q --depth 1 --filter=blob:none origin "$commit" && break
    [[ $i -eq 4 ]] && { echo "fetching $repo $commit failed" >&2; exit 1; }
    sleep $((2 ** i))
  done
  git -C "$dir" -c advice.detachedHead=false checkout -q FETCH_HEAD
}
fetch freecad "$PLANEGCS_REPO" "$PLANEGCS_FREECAD_COMMIT" '/src/Mod/Sketcher/App/planegcs/' '/LICENSE'
fetch eigen "$EIGEN_REPO" "$EIGEN_COMMIT" '/Eigen/' '/COPYING.MPL2' '/COPYING.README'

mkdir -p "$NEW/eigen"
cp -R "$WORK/freecad/src/Mod/Sketcher/App/planegcs" "$NEW/planegcs"
cp "$WORK/freecad/LICENSE" "$NEW/LICENSE-LGPL"
cp -R "$WORK/eigen/Eigen" "$NEW/eigen/Eigen"
cp "$WORK/eigen/COPYING.MPL2" "$NEW/LICENSE-MPL2"
cp "$WORK/eigen/COPYING.README" "$NEW/eigen/COPYING.README"
[[ -f "$NEW/planegcs/GCS.h" && -f "$NEW/eigen/Eigen/Dense" ]] || { echo "unexpected layout" >&2; exit 1; }

GOT="$(tree_sha "$NEW")"
if [[ $PRINT -eq 1 ]]; then echo "planegcs sha256: $GOT"; fi
if [[ -n "$PLANEGCS_SHA256" && "$GOT" != "$PLANEGCS_SHA256" ]]; then
  echo "checksum mismatch for PlaneGCS and Eigen: got $GOT, expected $PLANEGCS_SHA256" >&2
  rm -rf "$NEW" "$WORK"; exit 1
fi
if [[ -z "$PLANEGCS_SHA256" ]]; then
  echo "WARNING: no PLANEGCS_SHA256 in third_party/versions.env (got $GOT). Pin it." >&2
fi

# Outside a repository `git apply` would look for the enclosing one and skip the files: give it its own.
git -C "$NEW" init -q
git -C "$NEW" config core.autocrlf false
for p in "$ROOT"/third_party/patches/planegcs/*.patch; do
  # Windows checkouts may have CRLF patches.
  tr -d '\r' < "$p" > "$WORK/one.patch"
  git -C "$NEW" apply --whitespace=nowarn "$WORK/one.patch"
done
rm -rf "$NEW/.git"
[[ -f "$NEW/planegcs/aiocad_compat.h" ]] || { echo "the PlaneGCS patch wasn't applied" >&2; exit 1; }

echo "$VERSION" > "$NEW/.aiocad-version"
rm -rf "$DEST"; mv "$NEW" "$DEST"; rm -rf "$WORK"
echo "PlaneGCS (FreeCAD ${PLANEGCS_FREECAD_COMMIT:0:12}) and Eigen fetched: $DEST"
