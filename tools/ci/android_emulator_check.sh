#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# CI only: runs on a booted emulator (emulator-5554) from the repository root.
#  1. integration test (engine starts, frames are produced, orbit works)
#  2. installs the release app and takes a screenshot + logcat with the default rendering settings
#  3. relaunches it with diagnostic switches (debug.aiocad.* properties, KNOWN_GAPS G16): the GLES
#     fallback backend, with and without lit shading / post-processing
#  4. pixel check: the box must be visible in the default configuration
#  5. document flow integration test (new, edit, undo, save, reopen, recover)
#  6. kill test (acceptance test 5): add a box through UiAutomator, wait past the 30 s autosave,
#     `am force-stop`, restart, tap Recover, and the recovered document must render
# Each screenshot run creates its document through the UI (New, then Box), with taps found through
# UiAutomator, which reads Flutter's semantics tree.
# Usage: tools/ci/android_emulator_check.sh OUT_DIR
set -u
OUT="$(mkdir -p "${1:-evidence}" && cd "${1:-evidence}" && pwd)"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
APP_ID=io.github.madhurmishra9.aiocad
DEV=emulator-5554
cd "$ROOT/app"

# Whole-session logcat, so a hang or crash anywhere below leaves evidence.
adb -s "$DEV" logcat -v time > "$OUT/logcat-session.txt" 2>&1 &
LOGCAT_PID=$!
trap 'kill $LOGCAT_PID 2>/dev/null || true' EXIT

# Hard time limits: a stuck emulator or VM-service connection must not stall the job.
# One retry, because emulator connections are occasionally flaky.
test_rc=1
for attempt in 1 2; do
  echo "== integration test, attempt $attempt" | tee -a "$OUT/emulator-test.log"
  timeout -k 30 900 flutter test integration_test/cube_test.dart -d "$DEV" --timeout 10m 2>&1 \
    | tee -a "$OUT/emulator-test.log"
  test_rc=${PIPESTATUS[0]}
  [[ "$test_rc" == 0 ]] && break
  echo "== attempt $attempt failed (exit $test_rc)" | tee -a "$OUT/emulator-test.log"
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done

flow_rc=1
for attempt in 1 2; do
  echo "== document flow test, attempt $attempt" | tee -a "$OUT/emulator-flow-test.log"
  timeout -k 30 900 flutter test integration_test/document_flow_test.dart -d "$DEV" --timeout 10m 2>&1 \
    | tee -a "$OUT/emulator-flow-test.log"
  flow_rc=${PIPESTATUS[0]}
  [[ "$flow_rc" == 0 ]] && break
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done

draft_rc=1
for attempt in 1 2; do
  echo "== draft flow test, attempt $attempt" | tee -a "$OUT/emulator-draft-test.log"
  timeout -k 30 900 flutter test integration_test/draft_flow_test.dart -d "$DEV" --timeout 10m 2>&1 \
    | tee -a "$OUT/emulator-draft-test.log"
  draft_rc=${PIPESTATUS[0]}
  [[ "$draft_rc" == 0 ]] && break
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done

# The plan flow holds the screen at its 2D plan and its 3D preview (the constraint flow at its
# constrained box, the part flow at its finished enclosure, the sheet flow at its steps), with the view's name in a file
# `aiocad_shot` in its test folder, until that file is gone. The watcher takes the screenshot, then
# deletes the file. (`flutter test` relays the device's printed output only when the test ends.) The
# test's folder is under the app's own storage, readable with run-as since this build is debuggable,
# or under /data/local/tmp.
shot_watch() {  # shot_watch PREFIX LOG
  local name
  while :; do
    name="$(adb -s "$DEV" shell "find /data/local/tmp -name aiocad_shot -exec cat {} + 2>/dev/null; \
      run-as $APP_ID find . -name aiocad_shot -exec cat {} + 2>/dev/null" < /dev/null 2>/dev/null | tr -cd 'a-z0-9')"
    if [[ -n "$name" ]]; then
      adb -s "$DEV" exec-out screencap -p > "$OUT/$1$name.png" || true
      echo "== screenshot $1$name.png" | tee -a "$2"
      adb -s "$DEV" shell "find /data/local/tmp -name aiocad_shot -delete 2>/dev/null; \
        run-as $APP_ID find . -name aiocad_shot -delete 2>/dev/null" < /dev/null > /dev/null 2>&1 || true
    fi
    sleep 0.5
  done
}
rm -f "$OUT"/plan-*.png "$OUT"/sheet-*.png "$OUT"/building-*.png "$OUT/constraints.png" "$OUT/part.png"
: > "$OUT/emulator-plan-test.log"
shot_watch plan- "$OUT/emulator-plan-test.log" &
shot_watcher=$!
plan_rc=1
for attempt in 1 2; do
  echo "== plan flow test (acceptance test 1), attempt $attempt" | tee -a "$OUT/emulator-plan-test.log"
  timeout -k 30 900 flutter test integration_test/plan_flow_test.dart -d "$DEV" --timeout 10m \
    --dart-define=AIOCAD_SCREENSHOTS=true 2>&1 | tee -a "$OUT/emulator-plan-test.log"
  plan_rc=${PIPESTATUS[0]}
  [[ "$plan_rc" == 0 ]] && break
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done
kill "$shot_watcher" 2>/dev/null || true

: > "$OUT/emulator-constraint-test.log"
shot_watch "" "$OUT/emulator-constraint-test.log" &
shot_watcher=$!
rules_rc=1
for attempt in 1 2; do
  echo "== constraint flow test, attempt $attempt" | tee -a "$OUT/emulator-constraint-test.log"
  timeout -k 30 900 flutter test integration_test/constraint_flow_test.dart -d "$DEV" --timeout 10m \
    --dart-define=AIOCAD_SCREENSHOTS=true 2>&1 | tee -a "$OUT/emulator-constraint-test.log"
  rules_rc=${PIPESTATUS[0]}
  [[ "$rules_rc" == 0 ]] && break
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done
kill "$shot_watcher" 2>/dev/null || true

: > "$OUT/emulator-part-test.log"
shot_watch "" "$OUT/emulator-part-test.log" &
shot_watcher=$!
part_rc=1
for attempt in 1 2; do
  echo "== part flow test, attempt $attempt" | tee -a "$OUT/emulator-part-test.log"
  timeout -k 30 900 flutter test integration_test/part_flow_test.dart -d "$DEV" --timeout 10m \
    --dart-define=AIOCAD_SCREENSHOTS=true 2>&1 | tee -a "$OUT/emulator-part-test.log"
  part_rc=${PIPESTATUS[0]}
  [[ "$part_rc" == 0 ]] && break
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done
kill "$shot_watcher" 2>/dev/null || true

: > "$OUT/emulator-sheet-test.log"
shot_watch sheet- "$OUT/emulator-sheet-test.log" &
shot_watcher=$!
sheet_rc=1
for attempt in 1 2; do
  echo "== sheet flow test, attempt $attempt" | tee -a "$OUT/emulator-sheet-test.log"
  timeout -k 30 900 flutter test integration_test/sheet_flow_test.dart -d "$DEV" --timeout 10m \
    --dart-define=AIOCAD_SCREENSHOTS=true 2>&1 | tee -a "$OUT/emulator-sheet-test.log"
  sheet_rc=${PIPESTATUS[0]}
  [[ "$sheet_rc" == 0 ]] && break
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done
kill "$shot_watcher" 2>/dev/null || true

: > "$OUT/emulator-building-test.log"
shot_watch building- "$OUT/emulator-building-test.log" &
shot_watcher=$!
building_rc=1
for attempt in 1 2; do
  echo "== building flow test, attempt $attempt" | tee -a "$OUT/emulator-building-test.log"
  timeout -k 30 900 flutter test integration_test/building_flow_test.dart -d "$DEV" --timeout 10m \
    --dart-define=AIOCAD_SCREENSHOTS=true 2>&1 | tee -a "$OUT/emulator-building-test.log"
  building_rc=${PIPESTATUS[0]}
  [[ "$building_rc" == 0 ]] && break
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done
kill "$shot_watcher" 2>/dev/null || true

: > "$OUT/emulator-advanced-test.log"
shot_watch advanced- "$OUT/emulator-advanced-test.log" &
shot_watcher=$!
advanced_rc=1
for attempt in 1 2; do
  echo "== advanced flow test, attempt $attempt" | tee -a "$OUT/emulator-advanced-test.log"
  timeout -k 30 900 flutter test integration_test/advanced_flow_test.dart -d "$DEV" --timeout 10m \
    --dart-define=AIOCAD_SCREENSHOTS=true 2>&1 | tee -a "$OUT/emulator-advanced-test.log"
  advanced_rc=${PIPESTATUS[0]}
  [[ "$advanced_rc" == 0 ]] && break
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done
kill "$shot_watcher" 2>/dev/null || true

: > "$OUT/emulator-release-test.log"
shot_watch release- "$OUT/emulator-release-test.log" &
shot_watcher=$!
release_rc=1
for attempt in 1 2; do
  echo "== release flow test, attempt $attempt" | tee -a "$OUT/emulator-release-test.log"
  timeout -k 30 900 flutter test integration_test/release_flow_test.dart -d "$DEV" --timeout 10m \
    --dart-define=AIOCAD_SCREENSHOTS=true 2>&1 | tee -a "$OUT/emulator-release-test.log"
  release_rc=${PIPESTATUS[0]}
  [[ "$release_rc" == 0 ]] && break
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done
kill "$shot_watcher" 2>/dev/null || true

: > "$OUT/emulator-edit-test.log"
edit_rc=1
for attempt in 1 2; do
  echo "== edit flow test, attempt $attempt" | tee -a "$OUT/emulator-edit-test.log"
  timeout -k 30 900 flutter test integration_test/edit_flow_test.dart -d "$DEV" --timeout 10m 2>&1 \
    | tee -a "$OUT/emulator-edit-test.log"
  edit_rc=${PIPESTATUS[0]}
  [[ "$edit_rc" == 0 ]] && break
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
done

# Release build, installed once; the variants relaunch it with different debug properties.
timeout -k 30 900 flutter run --release -d "$DEV" --no-resident > "$OUT/run-release.log" 2>&1 || true

# Flutter builds its semantics tree once an accessibility client (UiAutomator) asks, so the first
# dump can come back before the labels exist: dump until the label shows up.
tap() {  # tap STEP LABEL [LABEL...]
  local step=$1 i xy label
  shift
  for i in 1 2 3 4 5 6; do
    adb -s "$DEV" shell uiautomator dump /sdcard/ui.xml > /dev/null 2>&1 || true
    adb -s "$DEV" pull /sdcard/ui.xml "$OUT/ui-$step.xml" > /dev/null 2>&1 || true
    for label in "$@"; do
      if xy="$(python3 -I "$ROOT/tools/ci/android_find.py" "$OUT/ui-$step.xml" "$label" 2>/dev/null)"; then
        echo "tap '$label' at $xy ($step)"
        adb -s "$DEV" shell input tap $xy
        return 0
      fi
    done
    sleep 3
  done
  echo "'$1' not found on screen (see ui-$step.xml)"
  return 1
}
# A new document with one box, through the UI. The new box is selected (orange): a tap beside it, in
# the upper part of the view, shows it in its own colour.
new_box() {  # new_box STEP
  tap "$1-new" New && sleep 3 && tap "$1-box" Box || return 1
  sleep 2
  local size
  size="$(adb -s "$DEV" shell wm size | sed -n 's/.*: //p' | tail -1 | tr -d '\r')"
  adb -s "$DEV" shell input tap $(( ${size%x*} / 2 )) $(( ${size#*x} * 27 / 100 ))
}

PROPS=(postprocess colorgrading lit backend)
shot() {  # shot NAME POSTPROCESS COLORGRADING LIT BACKEND  (debug.aiocad.* values)
  local name=$1; shift
  local values=("$@") k
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
  for k in 0 1 2 3; do
    adb -s "$DEV" shell setprop "debug.aiocad.${PROPS[$k]}" "${values[$k]}" || true
  done
  adb -s "$DEV" logcat -c || true
  adb -s "$DEV" shell am start -W -n "$APP_ID/.MainActivity" > "$OUT/start-$name.log" 2>&1 || true
  # Only noted: an emulator without a GPU says little about a phone (the brief wants 2.5 s there).
  echo "$name: the start took $(sed -n 's/^TotalTime: *//p' "$OUT/start-$name.log" | tr -d '\r') ms" | tee -a "${GITHUB_STEP_SUMMARY:-/dev/null}"
  sleep 10
  new_box "$name" || true
  sleep 10
  adb -s "$DEV" exec-out screencap -p > "$OUT/screen-$name.png" || true
  adb -s "$DEV" logcat -d -v time > "$OUT/logcat-$name-full.txt" || true
  grep -E "AIO-CAD|Filament|AndroidRuntime|FATAL" "$OUT/logcat-$name-full.txt" > "$OUT/logcat-$name.txt" || true
}

# default: the shipped configuration (Vulkan where the device has Vulkan 1.1, ADR-006); gated.
# opengl*: the GLES fallback, which renders wrongly on the emulator's GLES translator (G16); kept
# as evidence so a change in that behaviour shows up.
VARIANTS=(default opengl opengl-unlit-no-postprocess)
shot default                     1 1 1 default
shot opengl                      1 1 1 opengl
shot opengl-unlit-no-postprocess 0 1 0 opengl
for k in postprocess colorgrading lit; do adb -s "$DEV" shell setprop "debug.aiocad.$k" 1 || true; done
adb -s "$DEV" shell setprop debug.aiocad.backend default || true

# Kill test.
kill_test() {
  # Fresh app data, so the only recovery copy afterwards is this test's (not a screenshot run's).
  adb -s "$DEV" shell pm clear "$APP_ID" > /dev/null || return 1
  adb -s "$DEV" logcat -c || true
  adb -s "$DEV" shell am start -W -n "$APP_ID/.MainActivity" > /dev/null 2>&1 || return 1
  sleep 10
  new_box kill-test || return 1
  sleep 2
  adb -s "$DEV" exec-out screencap -p > "$OUT/kill-test-1-edited.png" || true
  echo "kill test: waiting for the 30 s autosave"
  sleep 40
  adb -s "$DEV" shell am force-stop "$APP_ID" || return 1
  adb -s "$DEV" shell am start -W -n "$APP_ID/.MainActivity" > /dev/null 2>&1 || return 1
  sleep 15
  adb -s "$DEV" exec-out screencap -p > "$OUT/kill-test-2-restarted.png" || true
  tap kill-test-recover Recover || return 1
  sleep 8
  adb -s "$DEV" exec-out screencap -p > "$OUT/kill-test-3-recovered.png" || true
  adb -s "$DEV" logcat -d -v time > "$OUT/logcat-kill-test-full.txt" || true
  python3 -I "$ROOT/tools/ci/check_cube_png.py" "$OUT/kill-test-3-recovered.png"
}
kill_test
kill_rc=$?

{
  echo "integration test exit code: $test_rc"
  echo "document flow test exit code: $flow_rc"
  echo "draft flow test exit code: $draft_rc"
  echo "plan flow test exit code: $plan_rc"
  # The plan on a phone: its drawing, then the 3D preview in its place (shaded walls).
  python3 -I "$ROOT/tools/ci/check_drawing_png.py" "$OUT/plan-2d.png"
  echo "plan-2d: exit $?"
  python3 -I "$ROOT/tools/ci/check_drawing_png.py" "$OUT/plan-3d.png" \
    --region 0.15,0.3,0.85,0.7 --shaded --min-fraction 0.15 --min-columns 0.3
  rc3=$?
  # The two views must differ: the same image twice would be a screen that never changed.
  if [[ -f "$OUT/plan-2d.png" ]] && cmp -s "$OUT/plan-2d.png" "$OUT/plan-3d.png"; then
    echo "plan-2d.png and plan-3d.png are the same image"; rc3=1
  fi
  echo "plan-3d: exit $rc3"
  echo "constraint flow test exit code: $rules_rc"
  echo "part flow test exit code: $part_rc"
  echo "sheet flow test exit code: $sheet_rc"
  echo "building flow test exit code: $building_rc"
  echo "advanced flow test exit code: $advanced_rc"
  echo "release flow test exit code: $release_rc"
  echo "edit flow test exit code: $edit_rc"
  # The constrained box, in the colour of what can't move.
  python3 -I "$ROOT/tools/ci/check_drawing_png.py" "$OUT/constraints.png" \
    --region 0.05,0.15,0.95,0.8 --colour 1F9D55 --min-fraction 0.001 --min-columns 0.3
  echo "constraints: exit $?"
  # The enclosure of acceptance test 2, shaded.
  python3 -I "$ROOT/tools/ci/check_drawing_png.py" "$OUT/part.png" \
    --region 0.05,0.2,0.95,0.8 --shaded --min-fraction 0.1 --min-columns 0.5
  echo "part: exit $?"
  echo "kill test exit code: $kill_rc"
  for name in "${VARIANTS[@]}"; do
    python3 -I "$ROOT/tools/ci/check_cube_png.py" "$OUT/screen-$name.png"
    echo "$name: exit $?"
    grep -hE "AIO-CAD.*(engine:|probe|material|rror)|FATAL" "$OUT/logcat-$name.txt" | head -4
  done
} 2>&1 | tee "$OUT/summary.txt"
default_rc=$(sed -n 's/^default: exit //p' "$OUT/summary.txt")
plan2d_rc=$(sed -n 's/^plan-2d: exit //p' "$OUT/summary.txt")
plan3d_rc=$(sed -n 's/^plan-3d: exit //p' "$OUT/summary.txt")
constraints_rc=$(sed -n 's/^constraints: exit //p' "$OUT/summary.txt")
partshot_rc=$(sed -n 's/^part: exit //p' "$OUT/summary.txt")

[[ "$test_rc" == 0 && "$flow_rc" == 0 && "$draft_rc" == 0 && "$plan_rc" == 0 && "$kill_rc" == 0 && "$default_rc" == 0 \
   && "$plan2d_rc" == 0 && "$plan3d_rc" == 0 && "$rules_rc" == 0 && "$part_rc" == 0 && "$sheet_rc" == 0 && "$building_rc" == 0 && "$advanced_rc" == 0 && "$release_rc" == 0 && "$edit_rc" == 0 \
   && "$constraints_rc" == 0 && "$partshot_rc" == 0 ]]
