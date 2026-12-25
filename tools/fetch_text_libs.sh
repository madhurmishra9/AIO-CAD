#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Fetch HarfBuzz (text shaping and glyph outlines) and SheenBidi (right-to-left text) at pinned
# commits (ADR-026).
#
# Usage: tools/fetch_text_libs.sh [--print-sha]
# Output: $DEPS/text/{harfbuzz,sheenbidi}, checked against TEXT_SHA256: the SHA-256 of every fetched
# file's path and content, sorted by path.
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

DEST="$DEPS/text"
STAMP="$DEST/.aiocad-version"
VERSION="$HARFBUZZ_COMMIT+$SHEENBIDI_COMMIT"
if [[ $PRINT -eq 0 && -f "$STAMP" && "$(cat "$STAMP")" == "$VERSION" ]]; then
  echo "HarfBuzz and SheenBidi present: $DEST"; exit 0
fi

sha() { if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }
# One digest for a tree: the sorted file list, then every file's content in that order.
tree_sha() {
  (cd "$1" && find . -type f -print | LC_ALL=C sort > "$WORK/list" && cat "$WORK/list" \
    && tr '\n' '\0' < "$WORK/list" | xargs -0 cat) | sha | cut -d' ' -f1
}

mkdir -p "$DEPS"
WORK="$DEPS/.text-fetch"
NEW="$DEPS/.text-new"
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
fetch harfbuzz "$HARFBUZZ_REPO" "$HARFBUZZ_COMMIT" '/src/*.h' '/src/*.hh' '/src/*.cc' '/src/OT/' '/src/graph/' '/COPYING'
fetch sheenbidi "$SHEENBIDI_REPO" "$SHEENBIDI_COMMIT" '/Headers/' '/Source/' '/LICENSE' '/NOTICE'

mkdir -p "$NEW/harfbuzz" "$NEW/sheenbidi"
cp -R "$WORK/harfbuzz/src" "$WORK/harfbuzz/COPYING" "$NEW/harfbuzz/"
cp -R "$WORK/sheenbidi/Headers" "$WORK/sheenbidi/Source" "$WORK/sheenbidi/LICENSE" "$WORK/sheenbidi/NOTICE" "$NEW/sheenbidi/"
[[ -f "$NEW/harfbuzz/src/harfbuzz.cc" && -f "$NEW/sheenbidi/Source/SheenBidi.c" ]] || { echo "unexpected layout" >&2; exit 1; }

GOT="$(tree_sha "$NEW")"
if [[ $PRINT -eq 1 ]]; then echo "text libraries sha256: $GOT"; fi
if [[ "$GOT" != "$TEXT_SHA256" ]]; then
  echo "checksum mismatch for HarfBuzz and SheenBidi: got $GOT, expected $TEXT_SHA256" >&2
  rm -rf "$NEW" "$WORK"; exit 1
fi

echo "$VERSION" > "$NEW/.aiocad-version"
rm -rf "$DEST"; mv "$NEW" "$DEST"; rm -rf "$WORK"
echo "HarfBuzz (${HARFBUZZ_COMMIT:0:12}) and SheenBidi (${SHEENBIDI_COMMIT:0:12}) fetched: $DEST"
