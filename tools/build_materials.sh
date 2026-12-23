#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Compile AIO-CAD's Filament materials on the build machine (see core/tools/matgen/matgen.cpp).
# Output: $DEPS/materials/<FILAMENT_VERSION>/*.filamat (used by every target build).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck disable=SC1091
source "$ROOT/third_party/versions.env"
DEPS="${AIOCAD_DEPS:-$ROOT/.deps}"
case "$(uname -s)" in
  Linux) HOST=linux; PKG=linux; GEN=(-G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++) ;;
  Darwin) HOST=macos; PKG=mac; GEN=(-G Ninja) ;;
  MINGW*|MSYS*|CYGWIN*) HOST=windows; PKG=windows; GEN=() ;;
  *) echo "unsupported host" >&2; exit 1 ;;
esac
OUT="$DEPS/materials/$FILAMENT_VERSION"
# Carriage returns are left out: a Windows checkout may have CRLF line endings (core/CMakeLists.txt
# computes the same hash).
SRC_HASH="$(cat "$ROOT/core/tools/matgen/matgen.cpp" "$ROOT/core/tools/matgen/CMakeLists.txt" | tr -d '\r' | (sha256sum 2>/dev/null || shasum -a 256) | cut -c1-16)"
if [[ -f "$OUT/.stamp" && "$(cat "$OUT/.stamp")" == "$SRC_HASH" ]]; then
  echo "materials up to date: $OUT"; exit 0
fi
"$ROOT/tools/fetch_filament.sh" --target "$HOST"
B="$DEPS/matgen-build"
cmake -S "$ROOT/core/tools/matgen" -B "$B" "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release \
  -DFILAMENT_HOST_ROOT="$DEPS/filament-$PKG/filament"
cmake --build "$B" --config Release
mkdir -p "$OUT"
EXE="$B/matgen"; [[ -x "$EXE" ]] || EXE="$B/Release/matgen.exe"
"$EXE" "$OUT"
echo "$SRC_HASH" > "$OUT/.stamp"
