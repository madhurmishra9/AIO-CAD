#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build AIOCADCore.xcframework: the core's C ABI with OCCT (static) and Filament linked in, as a
# dynamic framework for macOS (arm64), iOS devices (arm64) and the iOS simulator (arm64 + x86_64). The
# Flutter plugin uses it as a SwiftPM binary target (or a CocoaPods vendored framework).
#
# Usage: tools/build_apple_framework.sh [--slices "macos ios iossim"] [--out DIR] [--jobs N]
#
# Needs, per slice: tools/build_occt.sh --target <slice>, tools/fetch_filament.sh --target
# <macos|ios>, tools/build_materials.sh. Default output:
#   app/packages/aiocad_viewport/darwin/aiocad_viewport/AIOCADCore.xcframework (git-ignored)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SLICES="macos ios iossim"
OUT="$ROOT/app/packages/aiocad_viewport/darwin/aiocad_viewport/AIOCADCore.xcframework"
JOBS="$(sysctl -n hw.ncpu 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --slices) SLICES="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    --jobs) JOBS="$2"; shift 2 ;;
    -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done
[[ "$(uname -s)" == Darwin ]] || { echo "Apple frameworks are built on macOS" >&2; exit 1; }

NAME=AIOCADCore
BUNDLE_ID=io.github.madhurmishra9.aiocad.core
VERSION="$(sed -n 's/^project(aiocad_core VERSION \([0-9.]*\).*/\1/p' "$ROOT/core/CMakeLists.txt")"
MACOS_MIN=12.0
IOS_MIN=16.0
WORK="$ROOT/build/apple-framework"

info_plist() {  # <platform> <min-os-key> <min-os>
  cat <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>CFBundleExecutable</key><string>$NAME</string>
  <key>CFBundleIdentifier</key><string>$BUNDLE_ID</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>$NAME</string>
  <key>CFBundlePackageType</key><string>FMWK</string>
  <key>CFBundleShortVersionString</key><string>$VERSION</string>
  <key>CFBundleVersion</key><string>$VERSION</string>
  <key>CFBundleSupportedPlatforms</key><array><string>$1</string></array>
  <key>$2</key><string>$3</string>
</dict>
</plist>
EOF
}

module_map() {
  cat <<EOF
framework module $NAME {
  umbrella header "aiocad_core.h"
  export *
}
EOF
}

framework_args=()
for slice in $SLICES; do
  build="$WORK/build-$slice"
  args=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DAIOCAD_BUILD_TESTS=OFF)
  case "$slice" in
    macos)  args+=(-DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=$MACOS_MIN) ;;
    ios)    args+=(-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos -DCMAKE_OSX_ARCHITECTURES=arm64
                   -DCMAKE_OSX_DEPLOYMENT_TARGET=$IOS_MIN) ;;
    iossim) args+=(-DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
                   -DCMAKE_OSX_DEPLOYMENT_TARGET=$IOS_MIN) ;;
    *) echo "unknown slice: $slice" >&2; exit 2 ;;
  esac
  cmake -S "$ROOT/core" -B "$build" "${args[@]}"
  cmake --build "$build" --target aiocad_core --parallel "$JOBS"

  fw="$WORK/$slice/$NAME.framework"
  rm -rf "$fw"
  if [[ "$slice" == macos ]]; then
    # macOS frameworks are versioned bundles.
    v="$fw/Versions/A"
    mkdir -p "$v/Headers" "$v/Modules" "$v/Resources"
    cp "$build/libaiocad_core.dylib" "$v/$NAME"
    cp "$ROOT/bindings/aiocad_core.h" "$v/Headers/"
    module_map > "$v/Modules/module.modulemap"
    info_plist MacOSX LSMinimumSystemVersion "$MACOS_MIN" > "$v/Resources/Info.plist"
    ln -s A "$fw/Versions/Current"
    for l in "$NAME" Headers Modules Resources; do ln -s "Versions/Current/$l" "$fw/$l"; done
    install_name_tool -id "@rpath/$NAME.framework/Versions/A/$NAME" "$v/$NAME"
    bin="$v/$NAME"
  else
    platform=iPhoneOS; [[ "$slice" == iossim ]] && platform=iPhoneSimulator
    mkdir -p "$fw/Headers" "$fw/Modules"
    cp "$build/libaiocad_core.dylib" "$fw/$NAME"
    cp "$ROOT/bindings/aiocad_core.h" "$fw/Headers/"
    module_map > "$fw/Modules/module.modulemap"
    info_plist "$platform" MinimumOSVersion "$IOS_MIN" > "$fw/Info.plist"
    install_name_tool -id "@rpath/$NAME.framework/$NAME" "$fw/$NAME"
    bin="$fw/$NAME"
  fi
  strip -x "$bin"
  # Only the C ABI may be exported (core/CMakeLists.txt); catch a broken export list early.
  extra="$(nm -gU "$bin" | awk '{print $3}' | grep -v '^_ac_' || true)"
  if [[ -n "$extra" ]]; then
    echo "$slice: unexpected exported symbols:" >&2
    echo "$extra" | head -20 >&2
    exit 1
  fi
  echo "$slice: $(du -sh "$bin" | cut -f1) $(lipo -archs "$bin")"
  framework_args+=(-framework "$fw")
done

rm -rf "$OUT"
mkdir -p "$(dirname "$OUT")"
xcodebuild -create-xcframework "${framework_args[@]}" -output "$OUT"
echo "Wrote $OUT"
