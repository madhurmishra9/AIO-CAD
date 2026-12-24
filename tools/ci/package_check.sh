#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Starts an AppImage as somebody would who downloaded it, from another folder, with a document, and looks at the
# screen. Run it under xvfb-run. It needs no FUSE.
set -euo pipefail
IMAGE="$(readlink -f "$1")"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
cp "$ROOT/core/fuzz/corpus/load/seed3.aiocad" "$WORK/a plan – ä.aiocad"
cd "$WORK"
export XDG_DATA_HOME="$WORK/data" APPIMAGE_EXTRACT_AND_RUN=1 LD_LIBRARY_PATH=
"$IMAGE" "a plan – ä.aiocad" > log.txt 2>&1 & APP=$!
colours=0
for _ in $(seq 40); do
  sleep 1
  kill -0 "$APP" 2>/dev/null || { cat log.txt; echo "the app ended" >&2; exit 1; }
  colours=$(xwd -root -silent | xwdtopnm 2>/dev/null | ppmhist -noheader 2>/dev/null | wc -l)
  [[ "$colours" -gt 60 ]] && break
done
session="$(find data -name session.log -exec cat {} +)"
kill "$APP"; wait "$APP" 2>/dev/null || true
echo "$colours colours on the screen"; echo "$session"
[[ "$colours" -gt 60 ]] || { cat log.txt; echo "nothing to see" >&2; exit 1; }
grep -q "a document of" <<< "$session" || { echo "the document wasn't opened" >&2; exit 1; }
