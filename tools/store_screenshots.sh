#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Takes the pictures of the store listings and the README from the built Linux app, with the sample documents of
# the tests: fastlane/metadata/android/en-US/images and docs/images. Look at them before committing them: the
# places it taps are fixed.
#
# Usage: tools/store_screenshots.sh     (after `flutter build linux --release`; needs Xvfb, xdotool, ImageMagick)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP="$ROOT/app/build/linux/x64/release/bundle/aio_cad"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
cp "$ROOT/tests/fixtures/plan/house_20x30.aiocad" "$WORK/House.aiocad"
cp "$ROOT/tests/fixtures/part/enclosure.aiocad" "$WORK/Case.aiocad"
cp "$ROOT/tests/fixtures/draft/constraints.aiocad" "$WORK/Plate.aiocad"

# shot OUT WIDTHxHEIGHT SCALE DOCUMENT [x,y ...]: opens it, clicks at these places, takes a picture.
inner="$WORK/inner.sh"
cat > "$inner" <<'INNER'
out="$1"; width="${2%x*}"; height="${2#*x}"; scale="$3"; doc="$4"; shift 4
export GDK_SCALE="$scale" HOME; HOME="$(mktemp -d)"; export XDG_DATA_HOME="$HOME/data" XDG_CONFIG_HOME="$HOME/config"
mkdir -p "$XDG_DATA_HOME" "$XDG_CONFIG_HOME"
"$APP" "$doc" > /dev/null 2>&1 & app=$!
window=
for _ in $(seq 60); do
  window="$(xdotool search --name AIO-CAD 2> /dev/null | tail -1)" && [[ -n "$window" ]] && break
  sleep 0.3
done
xdotool windowsize "$window" "$width" "$height" windowmove "$window" 0 0
sleep 9
for at in "$@"; do
  xdotool mousemove $((${at%,*} * scale)) $((${at#*,} * scale)) click 1
  sleep 3
done
xdotool mousemove $((width - 1)) $((height - 1))
sleep 4
import -window root -resize "$RESIZE" +dither -colors 256 -strip PNG8:"$out"
kill "$app"; wait "$app" 2> /dev/null
rm -rf "$HOME"
INNER
export APP
shot() { export RESIZE; xvfb-run -a -s "-screen 0 $2x24" bash "$inner" "$@" || true; }

PHONE="$ROOT/fastlane/metadata/android/en-US/images/phoneScreenshots"; DESK="$ROOT/docs/images"
mkdir -p "$PHONE" "$DESK"
phone() { local out="$PHONE/$1.png"; shift; RESIZE=100% shot "$out" 1080x1920 3 "$@"; }
desk() { local out="$DESK/$1.png"; shift; RESIZE=1600x shot "$out" 2560x1440 2 "$@"; }
phone 1 "$WORK/House.aiocad" &
phone 2 "$WORK/House.aiocad" 184,32 &
phone 3 "$WORK/Case.aiocad" &
wait
phone 4 "$WORK/Case.aiocad" 340,32 300,328 248,537 &
phone 5 "$WORK/Plate.aiocad" 328,452 193,448 &
wait
desk plan "$WORK/House.aiocad" 1098,28 &
desk part "$WORK/Case.aiocad" &
desk sheet "$WORK/Case.aiocad" 1260,28 1160,328 771,577 &
wait
ls -lh "$PHONE" "$DESK"
