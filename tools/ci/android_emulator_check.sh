#!/usr/bin/env bash
# CI only: runs on a booted emulator (emulator-5554) from the repository root.
#  1. integration test (engine starts, frames are produced, orbit works)
#  2. installs the release app and takes a screenshot + logcat with the default rendering settings
#  3. relaunches it with diagnostic switches (debug.omnicad.* properties, KNOWN_GAPS G16) to narrow
#     down GPU-specific rendering problems
#  4. pixel check: the cube must be visible in the default configuration
# Usage: tools/ci/android_emulator_check.sh OUT_DIR
set -u
OUT="$(mkdir -p "${1:-evidence}" && cd "${1:-evidence}" && pwd)"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
APP_ID=dev.omnicad.omnicad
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

# Release build, installed once; the variants relaunch it with different debug properties.
timeout -k 30 900 flutter run --release -d "$DEV" --no-resident > "$OUT/run-release.log" 2>&1 || true

PROPS=(postprocess colorgrading lit backend)
shot() {  # shot NAME POSTPROCESS COLORGRADING LIT BACKEND  (debug.omnicad.* values)
  local name=$1; shift
  local values=("$@") k
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
  for k in 0 1 2 3; do
    adb -s "$DEV" shell setprop "debug.omnicad.${PROPS[$k]}" "${values[$k]}" || true
  done
  adb -s "$DEV" logcat -c || true
  adb -s "$DEV" shell am start -W -n "$APP_ID/.MainActivity" > "$OUT/start-$name.log" 2>&1 || true
  sleep 20
  adb -s "$DEV" exec-out screencap -p > "$OUT/screen-$name.png" || true
  adb -s "$DEV" logcat -d -v time > "$OUT/logcat-$name-full.txt" || true
  grep -E "OmniCAD|Filament|AndroidRuntime|FATAL" "$OUT/logcat-$name-full.txt" > "$OUT/logcat-$name.txt" || true
}

VARIANTS=(default no-postprocess unlit unlit-no-postprocess vulkan)
shot default              1 1 1 default
shot no-postprocess       0 1 1 default
shot unlit                1 1 0 default
shot unlit-no-postprocess 0 1 0 default
shot vulkan               1 1 1 vulkan
for k in postprocess colorgrading lit; do adb -s "$DEV" shell setprop "debug.omnicad.$k" 1 || true; done
adb -s "$DEV" shell setprop debug.omnicad.backend default || true

{
  echo "integration test exit code: $test_rc"
  for name in "${VARIANTS[@]}"; do
    python3 -I "$ROOT/tools/ci/check_cube_png.py" "$OUT/screen-$name.png"
    echo "$name: exit $?"
    grep -hE "OmniCAD.*(engine:|probe|material|rror)|FATAL" "$OUT/logcat-$name.txt" | head -4
  done
} 2>&1 | tee "$OUT/summary.txt"
default_rc=$(sed -n 's/^default: exit //p' "$OUT/summary.txt")

[[ "$test_rc" == 0 && "$default_rc" == 0 ]]
