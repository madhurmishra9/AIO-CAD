#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# CI only: the Linux bundle uses one C++ runtime for the engine (see the comment in
# app/packages/aiocad_viewport/linux/CMakeLists.txt). Without it, any C++ exception in the engine
# aborted the app, and a failed viewport start hung it.
#  1. libc++abi.so.1 and libc++.so.1 must be the executable's first dependencies;
#  2. the app opens a malformed DXF from the command line: the import fails, the app stays up;
#  3. with no Vulkan driver, the app opens a drawing: the viewport is unavailable, the app stays up.
# "Stays up": still running after 15 s, and no "terminate called" in its output.
# Needs: Xvfb (xvfb-run). Usage: tools/ci/linux_runtime_check.sh BUNDLE_DIR OUT_DIR
set -u
BUNDLE="$(cd "$1" && pwd)"
OUT="$(mkdir -p "$2" && cd "$2" && pwd)"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
APP="$BUNDLE/aio_cad"
fail=0

first="$(readelf -d "$APP" | awk '/NEEDED/ {gsub(/[][]/, "", $5); print $5}' | head -2 | tr '\n' ' ')"
if [ "$first" != "libc++abi.so.1 libc++.so.1 " ]; then
  echo "::error::the executable's first dependencies are '$first', expected 'libc++abi.so.1 libc++.so.1'"
  fail=1
fi

# Runs the app on $2 for 15 s (with the environment in $3...); it must still be running.
stays_up() {
  local name="$1" file="$2"
  shift 2
  local home
  home="$(mktemp -d)"
  env HOME="$home" "$@" timeout 15 xvfb-run -a "$APP" "$file" > "$OUT/$name.log" 2>&1
  local rc=$?
  rm -rf "$home"
  if [ "$rc" != 124 ] || grep -q "terminate called" "$OUT/$name.log"; then
    echo "::error::$name: the app exited (status $rc) instead of reporting the error"
    tail -20 "$OUT/$name.log"
    fail=1
  else
    echo "$name: the app stayed up"
  fi
}

garbage="$(mktemp --suffix=.dxf)"
head -c 4096 /dev/urandom > "$garbage"
stays_up malformed-dxf "$garbage"
rm -f "$garbage"
stays_up no-vulkan "$ROOT/tests/fixtures/dxf/full_r2013.dxf" VK_ICD_FILENAMES=/nonexistent/icd.json \
  VK_DRIVER_FILES=/nonexistent/icd.json
exit $fail
