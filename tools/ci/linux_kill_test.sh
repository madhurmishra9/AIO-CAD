#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# CI only, acceptance test 5 ("a killed app loses at most 30 s of work") with a real kill:
#  1. start the Linux release bundle under Xvfb with a one-box document (tests/fixtures)
#  2. click the Box tool (an unsaved edit: a second box), wait past the 30 s autosave
#  3. kill -9 the app
#  4. the recovery copy must hold both boxes
#  5. restart: the start screen offers the copy; click Recover, and the recovered document must
#     render (tools/ci/check_cube_png.py). The click position is the Recover button on a
#     1280×720 start screen with no other open documents; screenshots are kept as evidence.
# Needs: Xvfb, xdotool, xwd, netpbm. Usage: tools/ci/linux_kill_test.sh BUNDLE_DIR OUT_DIR
set -u
BUNDLE="$(cd "$1" && pwd)"
OUT="$(mkdir -p "$2" && cd "$2" && pwd)"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DISPLAY_NUM=:98
WORK="$(mktemp -d)"
RECOVERY="$WORK/.local/share/io.github.madhurmishra9.aiocad/recovery"
APP=

Xvfb "$DISPLAY_NUM" -screen 0 1280x720x24 >/dev/null 2>&1 &
XVFB=$!
trap 'kill $APP $XVFB 2>/dev/null || true' EXIT
sleep 2
export DISPLAY="$DISPLAY_NUM"
shot() { xwd -root -silent | xwdtopnm 2>/dev/null | pnmtopng > "$OUT/$1"; }
start() { (cd "$BUNDLE" && HOME="$WORK" XDG_DATA_HOME= exec ./aio_cad "$@") >> "$OUT/kill-test-app.log" 2>&1 & APP=$!; }

cp "$ROOT/tests/fixtures/one_box.aiocad" "$WORK/one_box.aiocad"
start "$WORK/one_box.aiocad"
sleep 10
xdotool mousemove 36 130 click 1   # the Box tool in the desktop tool rail
sleep 2
shot kill-test-1-edited.png
echo "waiting for the 30 s autosave"
sleep 40
kill -9 "$APP"
wait "$APP" 2>/dev/null
echo "killed"

rc=0
ls -la "$RECOVERY" > "$OUT/kill-test-recovery.txt" 2>&1 || true
copy="$(ls "$RECOVERY"/*.aiocad 2>/dev/null | head -1)"
if [[ -z "$copy" ]]; then
  echo "FAIL: no recovery copy in $RECOVERY"
  rc=1
else
  boxes="$(python3 -I -c '
import json, sys, zipfile
doc = json.loads(zipfile.ZipFile(sys.argv[1]).read("document.json"))
print(sum(1 for e in doc["entities"] if e["type"] == "body"))' "$copy")"
  echo "recovery copy $(basename "$copy"): $boxes boxes"
  [[ "$boxes" == 2 ]] || { echo "FAIL: expected 2 boxes (the fixture's and the unsaved one)"; rc=1; }
fi

start
sleep 10
shot kill-test-2-restarted.png
xdotool mousemove 903 204 click 1   # Recover
sleep 5
shot kill-test-3-recovered.png
kill -0 "$APP" 2>/dev/null || { echo "FAIL: the app did not come back up (see kill-test-app.log)"; rc=1; }
python3 -I "$ROOT/tools/ci/check_cube_png.py" "$OUT/kill-test-3-recovered.png" || { echo "FAIL: the recovered document isn't shown"; rc=1; }
exit $rc
