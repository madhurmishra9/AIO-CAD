#!/usr/bin/env bash
# CI only: runs on a booted emulator (emulator-5554) from the repository root.
#  1. integration test (engine starts, frames are produced, orbit works)
#  2. screenshot + logcat of the release app with Flutter's default renderer (Impeller)
#  3. the same with Impeller off (debug build), to tell an engine bug from a compositor limitation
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

shot() {  # shot NAME FLUTTER_RUN_ARGS...
  local name=$1; shift
  adb -s "$DEV" shell am force-stop "$APP_ID" || true
  adb -s "$DEV" logcat -c || true
  timeout -k 30 600 flutter run -d "$DEV" --no-resident "$@" > "$OUT/run-$name.log" 2>&1 || true
  sleep 20
  adb -s "$DEV" exec-out screencap -p > "$OUT/screen-$name.png" || true
  adb -s "$DEV" logcat -d -v time > "$OUT/logcat-$name-full.txt" || true
  grep -E "Filament|flutter|OmniCAD|omnicad|EGL|Impeller|AndroidRuntime|FATAL|SurfaceProducer|ImageReader" \
    "$OUT/logcat-$name-full.txt" > "$OUT/logcat-$name.txt" || true
}

shot impeller --release
shot no-impeller --debug --no-enable-impeller

{
  echo "integration test exit code: $test_rc"
  python3 -I "$ROOT/tools/ci/check_cube_png.py" "$OUT/screen-impeller.png"; default_rc=$?
  python3 -I "$ROOT/tools/ci/check_cube_png.py" "$OUT/screen-no-impeller.png" || true
  echo "default configuration pixel check exit code: $default_rc"
} 2>&1 | tee "$OUT/summary.txt"
default_rc=$(sed -n 's/^default configuration pixel check exit code: //p' "$OUT/summary.txt")

[[ "$test_rc" == 0 && "$default_rc" == 0 ]]
