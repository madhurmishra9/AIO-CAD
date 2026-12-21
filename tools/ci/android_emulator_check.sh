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

shot() {  # shot NAME POSTPROCESS COLORGRADING
  local name=$1
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
  adb -s "$DEV" shell setprop debug.omnicad.postprocess "$2" || true
  adb -s "$DEV" shell setprop debug.omnicad.colorgrading "$3" || true
  adb -s "$DEV" logcat -c || true
  adb -s "$DEV" shell am start -W -n "$APP_ID/.MainActivity" > "$OUT/start-$name.log" 2>&1 || true
  sleep 20
  adb -s "$DEV" exec-out screencap -p > "$OUT/screen-$name.png" || true
  adb -s "$DEV" logcat -d -v time > "$OUT/logcat-$name-full.txt" || true
  grep -E "OmniCAD|Filament|AndroidRuntime|FATAL" "$OUT/logcat-$name-full.txt" > "$OUT/logcat-$name.txt" || true
}

shot default 1 1
shot no-colorgrading 1 0
shot no-postprocess 0 1
adb -s "$DEV" shell setprop debug.omnicad.postprocess 1 || true
adb -s "$DEV" shell setprop debug.omnicad.colorgrading 1 || true

{
  echo "integration test exit code: $test_rc"
  for name in default no-colorgrading no-postprocess; do
    python3 -I "$ROOT/tools/ci/check_cube_png.py" "$OUT/screen-$name.png"
    echo "$name: exit $?"
    grep -hE "OmniCAD.*(engine:|probe)" "$OUT/logcat-$name.txt" | head -3
  done
} 2>&1 | tee "$OUT/summary.txt"
default_rc=$(sed -n 's/^default: exit //p' "$OUT/summary.txt")

[[ "$test_rc" == 0 && "$default_rc" == 0 ]]
