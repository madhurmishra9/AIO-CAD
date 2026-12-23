#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# CI only: starts the Linux release bundle under Xvfb with a one-box document
# (tests/fixtures/one_box.aiocad, passed on the command line), takes a screenshot before and after
# an orbit drag, and fails unless both show the box (tools/ci/check_cube_png.py). Then opens the
# DXF fixture, which shows in Draft mode, and fails unless its line work is on screen
# (tools/ci/check_drawing_png.py). Then a constrained plate (tests/fixtures/draft), which must be
# drawn in the colour of what can't move. Then opens the 20 ft x 30 ft house of the plan flow test
# (tests/fixtures/plan), which shows in Plan mode: its drawing must be on screen, and once the
# 3D preview is opened (the app bar's 3D button), shaded walls beside it. Last the enclosure of the
# part flow test (tests/fixtures/part): a shaded solid, built when the file is opened.
# Needs: Xvfb, xdotool, xwd (x11-apps), xwdtopnm + pnmtopng (netpbm).
# Usage: tools/ci/linux_screenshot_check.sh BUNDLE_DIR OUT_DIR
set -u
BUNDLE="$(cd "$1" && pwd)"
OUT="$(mkdir -p "$2" && cd "$2" && pwd)"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DISPLAY_NUM=:97

Xvfb "$DISPLAY_NUM" -screen 0 1280x720x24 >/dev/null 2>&1 &
XVFB=$!
trap 'kill $APP $XVFB 2>/dev/null || true' EXIT
sleep 2
export DISPLAY="$DISPLAY_NUM"
# A copy, so autosave and recent files never touch the repository; a fresh HOME for app data.
WORK="$(mktemp -d)"
cp "$ROOT/tests/fixtures/one_box.aiocad" "$WORK/one_box.aiocad"
(cd "$BUNDLE" && HOME="$WORK" exec ./aio_cad "$WORK/one_box.aiocad") > "$OUT/linux-app.log" 2>&1 &
APP=$!
sleep 10

shot() { xwd -root -silent | xwdtopnm 2>/dev/null | pnmtopng > "$OUT/$1"; }
shot linux-app-1.png
xdotool mousemove 640 400 mousedown 1 mousemove 690 410 mousemove 740 420 mousemove 790 430 mouseup 1
sleep 2
shot linux-app-2.png

rc=0
python3 -I "$ROOT/tools/ci/check_cube_png.py" "$OUT/linux-app-1.png" || rc=1
python3 -I "$ROOT/tools/ci/check_cube_png.py" "$OUT/linux-app-2.png" || rc=1
if cmp -s "$OUT/linux-app-1.png" "$OUT/linux-app-2.png"; then
  echo "orbit drag did not change the image"
  rc=1
fi
kill -0 $APP 2>/dev/null || { echo "app exited early (see linux-app.log)"; rc=1; }
kill $APP 2>/dev/null; wait $APP 2>/dev/null

# A drawing (M2): the DXF fixture opens in Draft mode, framed; its line work must be on screen.
WORK2="$(mktemp -d)"
cp "$ROOT/tests/fixtures/dxf/full_r2013.dxf" "$WORK2/drawing.dxf"
(cd "$BUNDLE" && HOME="$WORK2" exec ./aio_cad "$WORK2/drawing.dxf") > "$OUT/linux-drawing.log" 2>&1 &
APP=$!
sleep 10
shot linux-drawing.png
# Since its hatches are shown (M3) the fixture is taller than it is wide: framed, its line work
# spans about a quarter of the view's width.
python3 -I "$ROOT/tools/ci/check_drawing_png.py" "$OUT/linux-drawing.png" --min-columns 0.2 || rc=1
kill -0 $APP 2>/dev/null || { echo "app exited early (see linux-drawing.log)"; rc=1; }
kill $APP 2>/dev/null; wait $APP 2>/dev/null
# A constrained drawing (M4): its glyphs and dimensions, and the plate in the "fully constrained" green.
WORK4="$(mktemp -d)"
cp "$ROOT/tests/fixtures/draft/constraints.aiocad" "$WORK4/constraints.aiocad"
(cd "$BUNDLE" && HOME="$WORK4" exec ./aio_cad "$WORK4/constraints.aiocad") > "$OUT/linux-constraints.log" 2>&1 &
APP=$!
sleep 10
shot linux-constraints.png
python3 -I "$ROOT/tools/ci/check_drawing_png.py" "$OUT/linux-constraints.png" \
  --region 0.1,0.15,0.73,0.88 --colour 1F9D55 --min-fraction 0.002 --min-columns 0.3 || rc=1
kill -0 $APP 2>/dev/null || { echo "app exited early (see linux-constraints.log)"; rc=1; }
kill $APP 2>/dev/null; wait $APP 2>/dev/null
# A plan (M3), in 2D and then with the 3D preview beside it.
WORK3="$(mktemp -d)"
cp "$ROOT/tests/fixtures/plan/house_20x30.aiocad" "$WORK3/house.aiocad"
(cd "$BUNDLE" && HOME="$WORK3" exec ./aio_cad "$WORK3/house.aiocad") > "$OUT/linux-plan.log" 2>&1 &
APP=$!
sleep 10
shot linux-plan-2d.png
python3 -I "$ROOT/tools/ci/check_drawing_png.py" "$OUT/linux-plan-2d.png" || rc=1
xdotool mousemove 1100 28 click 1  # the 3D preview button, left of Undo, at 1280 x 720
sleep 8
shot linux-plan-3d.png
# The preview takes the middle of the window, between the drawing and the panels.
python3 -I "$ROOT/tools/ci/check_drawing_png.py" "$OUT/linux-plan-3d.png" \
  --region 0.42,0.2,0.72,0.9 --shaded --min-fraction 0.15 --min-columns 0.5 || rc=1
kill -0 $APP 2>/dev/null || { echo "app exited early (see linux-plan.log)"; rc=1; }
kill $APP 2>/dev/null; wait $APP 2>/dev/null
# A part (M5): the enclosure with its bosses and the hole for a fan.
WORK5="$(mktemp -d)"
cp "$ROOT/tests/fixtures/part/enclosure.aiocad" "$WORK5/enclosure.aiocad"
(cd "$BUNDLE" && HOME="$WORK5" exec ./aio_cad "$WORK5/enclosure.aiocad") > "$OUT/linux-part.log" 2>&1 &
APP=$!
sleep 10
shot linux-part.png
python3 -I "$ROOT/tools/ci/check_drawing_png.py" "$OUT/linux-part.png" \
  --region 0.08,0.2,0.7,0.85 --shaded --min-fraction 0.15 --min-columns 0.5 || rc=1
kill -0 $APP 2>/dev/null || { echo "app exited early (see linux-part.log)"; rc=1; }
exit $rc
