#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Fetch libdxfrw from LibreCAD's repository (libraries/libdxfrw) at the pinned commit (ADR-016), and apply
# third_party/patches/libdxfrw.
#
# Usage: tools/fetch_libdxfrw.sh [--print-sha]
# Output: $DEPS/libdxfrw/{src,COPYING,NOTICE,AUTHORS,libdxfrw_sources.cmake}, checked against
# LIBDXFRW_SHA256: the SHA-256 of `sha256sum` over every copied file, sorted by path,
# before patching.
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

DEST="$DEPS/libdxfrw"
STAMP="$DEST/.aiocad-version"

sha() { if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }
PATCHES=("$ROOT"/third_party/patches/libdxfrw/*.patch)
# Windows checkouts may have CRLF patches.
VERSION="$LIBDXFRW_LIBRECAD_COMMIT+$(cat "${PATCHES[@]}" | tr -d '\r' | sha | cut -c1-16)"
if [[ $PRINT -eq 0 && -f "$STAMP" && "$(cat "$STAMP")" == "$VERSION" ]]; then
  echo "libdxfrw (LibreCAD ${LIBDXFRW_LIBRECAD_COMMIT:0:12}) present: $DEST"; exit 0
fi

# One digest for a tree: per-file digests of every file, sorted by path, hashed again.
# One "hash  path" line per file, written out here: MSYS sha256sum marks files "*path" (binary mode),
# which would make the list, and so the tree hash, differ on Windows.
tree_sha() {
  (cd "$1" && find . -type f ! -name .aiocad-version -print | LC_ALL=C sort | while read -r f; do
    printf '%s  %s\n' "$(sha "$f" | cut -d' ' -f1)" "$f"
  done) | sha | cut -d' ' -f1
}

mkdir -p "$DEPS"
WORK="$DEPS/.libdxfrw-fetch"
rm -rf "$WORK"; mkdir -p "$WORK"
git -C "$WORK" init -q
git -C "$WORK" remote add origin "$LIBDXFRW_REPO"
git -C "$WORK" config core.sparseCheckout true
# Keep the bytes as committed (Windows runners default to autocrlf), so the tree hash matches.
git -C "$WORK" config core.autocrlf false
git -C "$WORK" config core.eol lf
printf '/libraries/libdxfrw/src/\n/libraries/libdxfrw/COPYING\n/libraries/libdxfrw/NOTICE\n/libraries/libdxfrw/AUTHORS\n/libraries/libdxfrw/libdxfrw_sources.cmake\n' \
  > "$WORK/.git/info/sparse-checkout"
for i in 1 2 3 4; do
  git -C "$WORK" fetch -q --depth 1 --filter=blob:none origin "$LIBDXFRW_LIBRECAD_COMMIT" && break
  [[ $i -eq 4 ]] && { echo "fetching LibreCAD $LIBDXFRW_LIBRECAD_COMMIT failed" >&2; exit 1; }
  sleep $((2 ** i))
done
git -C "$WORK" -c advice.detachedHead=false checkout -q FETCH_HEAD

NEW="$DEPS/.libdxfrw-new"
rm -rf "$NEW"; mkdir -p "$NEW"
cp -R "$WORK/libraries/libdxfrw/." "$NEW/"
GOT="$(tree_sha "$NEW")"
if [[ $PRINT -eq 1 ]]; then echo "libdxfrw sha256: $GOT"; fi
if [[ -n "$LIBDXFRW_SHA256" && "$GOT" != "$LIBDXFRW_SHA256" ]]; then
  echo "checksum mismatch for libdxfrw: got $GOT, expected $LIBDXFRW_SHA256" >&2; rm -rf "$NEW" "$WORK"; exit 1
fi
if [[ -z "$LIBDXFRW_SHA256" ]]; then
  echo "WARNING: no LIBDXFRW_SHA256 in third_party/versions.env (got $GOT). Pin it." >&2
fi
[[ -f "$NEW/src/libdxfrw.h" && -f "$NEW/libdxfrw_sources.cmake" ]] || { echo "unexpected libdxfrw layout" >&2; exit 1; }

# Outside a repository `git apply` would look for the enclosing one and skip the files: give it its own.
git -C "$NEW" init -q
git -C "$NEW" config core.autocrlf false
for p in "${PATCHES[@]}"; do
  tr -d '\r' < "$p" > "$WORK/one.patch"
  git -C "$NEW" apply --whitespace=nowarn "$WORK/one.patch"
done
rm -rf "$NEW/.git"
grep -q 'bool ispol{}' "$NEW/src/drw_entities.h" || { echo "the libdxfrw patch wasn't applied" >&2; exit 1; }

echo "$VERSION" > "$NEW/.aiocad-version"
rm -rf "$DEST"; mv "$NEW" "$DEST"; rm -rf "$WORK"
echo "libdxfrw (LibreCAD ${LIBDXFRW_LIBRECAD_COMMIT:0:12}) fetched: $DEST"
