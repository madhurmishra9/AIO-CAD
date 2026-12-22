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
# The release app is started with a one-box document (tests/fixtures/one_box.aiocad), pushed to
# the app's external files folder and passed as Flutter's dart_entrypoint_args intent extra.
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

# Release build, installed once; the variants relaunch it with different debug properties.
timeout -k 30 900 flutter run --release -d "$DEV" --no-resident > "$OUT/run-release.log" 2>&1 || true

DOC="/storage/emulated/0/Android/data/$APP_ID/files/one_box.aiocad"
adb -s "$DEV" shell mkdir -p "$(dirname "$DOC")" || true
adb -s "$DEV" push "$ROOT/tests/fixtures/one_box.aiocad" "$DOC" > "$OUT/push-fixture.log" 2>&1 || true

PROPS=(postprocess colorgrading lit backend)
shot() {  # shot NAME POSTPROCESS COLORGRADING LIT BACKEND  (debug.aiocad.* values)
  local name=$1; shift
  local values=("$@") k
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
  for k in 0 1 2 3; do
    adb -s "$DEV" shell setprop "debug.aiocad.${PROPS[$k]}" "${values[$k]}" || true
  done
  adb -s "$DEV" logcat -c || true
  adb -s "$DEV" shell am start -W -n "$APP_ID/.MainActivity" --esal dart_entrypoint_args "$DOC" \
    > "$OUT/start-$name.log" 2>&1 || true
  sleep 20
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

# Kill test. Flutter builds its semantics tree once an accessibility client (UiAutomator) asks, so
# the first dump can come back before the labels exist: dump until the label shows up.
tap() {  # tap LABEL STEP
  local i xy
  for i in 1 2 3 4 5; do
    adb -s "$DEV" shell uiautomator dump /sdcard/ui.xml > /dev/null 2>&1 || true
    adb -s "$DEV" pull /sdcard/ui.xml "$OUT/ui-$2.xml" > /dev/null 2>&1 || true
    if xy="$(python3 -I "$ROOT/tools/ci/android_find.py" "$OUT/ui-$2.xml" "$1")"; then
      echo "kill test: tap '$1' at $xy"
      adb -s "$DEV" shell input tap $xy
      return 0
    fi
    sleep 3
  done
  echo "kill test: '$1' not found on screen (see ui-$2.xml)"
  return 1
}
kill_test() {
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
  adb -s "$DEV" logcat -c || true
  adb -s "$DEV" shell am start -W -n "$APP_ID/.MainActivity" --esal dart_entrypoint_args "$DOC" > /dev/null 2>&1 || return 1
  sleep 15
  tap Box add-box || return 1
  sleep 2
  adb -s "$DEV" exec-out screencap -p > "$OUT/kill-test-1-edited.png" || true
  echo "kill test: waiting for the 30 s autosave"
  sleep 40
  adb -s "$DEV" shell am force-stop "$APP_ID" || return 1
  adb -s "$DEV" shell am start -W -n "$APP_ID/.MainActivity" > /dev/null 2>&1 || return 1
  sleep 15
  adb -s "$DEV" exec-out screencap -p > "$OUT/kill-test-2-restarted.png" || true
  tap Recover recover || return 1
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
  echo "kill test exit code: $kill_rc"
  for name in "${VARIANTS[@]}"; do
    python3 -I "$ROOT/tools/ci/check_cube_png.py" "$OUT/screen-$name.png"
    echo "$name: exit $?"
    grep -hE "AIO-CAD.*(engine:|probe|material|rror)|FATAL" "$OUT/logcat-$name.txt" | head -4
  done
} 2>&1 | tee "$OUT/summary.txt"
default_rc=$(sed -n 's/^default: exit //p' "$OUT/summary.txt")

[[ "$test_rc" == 0 && "$flow_rc" == 0 && "$kill_rc" == 0 && "$default_rc" == 0 ]]
