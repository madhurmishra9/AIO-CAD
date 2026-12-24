#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build Open CASCADE (OCCT) for one target (ADR-003, ADR-004): shared libraries, except on Apple
# targets, where OCCT is static and linked into AIOCADCore.framework (tools/build_apple_framework.sh).
#
# Usage: tools/build_occt.sh --target <linux|android-arm64|android-x86_64|macos|ios|iossim|windows>
#                            [--jobs N] [--deps-dir DIR] [--clean] [--print-recipe]
#
# --print-recipe prints the build inputs (pin, target, configure options) and exits. CI caches are
# keyed by its hash, so an edit to this script rebuilds only the targets whose options it changes.
#
# Output: $DEPS/occt/<target>/install/{include,lib,...}
# Environment:
#   ANDROID_NDK_HOME   required for android-* targets
#   AIOCAD_DEPS       overrides the default deps dir (<repo>/.deps)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck disable=SC1091
source "$ROOT/third_party/versions.env"

TARGET=""
JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
DEPS="${AIOCAD_DEPS:-$ROOT/.deps}"
CLEAN=0
PRINT=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --target) TARGET="$2"; shift 2 ;;
    --jobs) JOBS="$2"; shift 2 ;;
    --deps-dir) DEPS="$2"; shift 2 ;;
    --clean) CLEAN=1; shift ;;
    --print-recipe) PRINT=1; shift ;;
    -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done
[[ -n "$TARGET" ]] || { echo "--target is required" >&2; exit 2; }

SRC="$DEPS/src/occt"
OUT="$DEPS/occt/$TARGET"
BUILD="$OUT/build"
INSTALL="$OUT/install"

# --- common options -------------------------------------------------------
# Only kernel + modelling + data exchange. Visualization toolkits that DataExchange (XCAF)
# depends on are pulled in automatically by OCCT's dependency resolution, but without OpenGL,
# FreeType, Tk or X11.
LIBTYPE=Shared
case "$TARGET" in macos|ios|iossim) LIBTYPE=Static ;; esac
COMMON=(
  -G Ninja
  -DCMAKE_BUILD_TYPE=Release
  -DCMAKE_INSTALL_PREFIX="$INSTALL"
  -DBUILD_LIBRARY_TYPE="$LIBTYPE"
  -DBUILD_CPP_STANDARD=C++17
  -DBUILD_MODULE_FoundationClasses=ON
  -DBUILD_MODULE_ModelingData=ON
  -DBUILD_MODULE_ModelingAlgorithms=ON
  -DBUILD_MODULE_DataExchange=ON
  -DBUILD_MODULE_ApplicationFramework=OFF
  -DBUILD_MODULE_Visualization=OFF
  -DBUILD_MODULE_Draw=OFF
  -DBUILD_MODULE_DETools=OFF
  -DBUILD_DOC_Overview=OFF
  -DBUILD_SAMPLES_QT=OFF
  -DBUILD_Inspector=OFF
  -DBUILD_USE_PCH=OFF
  # Keep the range checks. Without them OCCT's own mistakes with a shape it can't handle read through
  # bad pointers and end the app; with them they are errors, which it handles or we report.
  -DBUILD_RELEASE_DISABLE_EXCEPTIONS=OFF
  -DUSE_TK=OFF -DUSE_FREETYPE=OFF -DUSE_FREEIMAGE=OFF -DUSE_FFMPEG=OFF -DUSE_OPENVR=OFF
  -DUSE_RAPIDJSON=OFF -DUSE_DRACO=OFF -DUSE_TBB=OFF -DUSE_VTK=OFF -DUSE_EIGEN=OFF
  -DUSE_OPENGL=OFF -DUSE_GLES2=OFF -DUSE_XLIB=OFF -DUSE_D3D=OFF
  -DINSTALL_DIR_LAYOUT=Unix
)
FP_FLAGS="-ffp-contract=off"

case "$TARGET" in
  linux)
    # clang + libc++ to match Filament's prebuilt Linux libraries (ADR-006).
    EXTRA=(
      -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
      -DCMAKE_CXX_FLAGS="-stdlib=libc++ $FP_FLAGS"
      -DCMAKE_C_FLAGS="$FP_FLAGS"
      -DCMAKE_SHARED_LINKER_FLAGS="-stdlib=libc++"
      -DCMAKE_EXE_LINKER_FLAGS="-stdlib=libc++"
    )
    ;;
  android-arm64|android-x86_64)
    # The recipe names the NDK by version, so printing it needs no NDK.
    if [[ $PRINT -eq 1 ]]; then ANDROID_NDK_HOME="${ANDROID_NDK_HOME:-<ndk>}"; fi
    : "${ANDROID_NDK_HOME:?ANDROID_NDK_HOME must point at an Android NDK}"
    ABI=arm64-v8a; [[ "$TARGET" == android-x86_64 ]] && ABI=x86_64
    EXTRA=(
      -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake"
      -DANDROID_ABI="$ABI"
      -DANDROID_PLATFORM="android-$ANDROID_MIN_SDK"
      -DANDROID_STL=c++_shared
      -DCMAKE_CXX_FLAGS="$FP_FLAGS"
      -DCMAKE_C_FLAGS="$FP_FLAGS"
    )
    ;;
  macos)
    EXTRA=(
      -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
      -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0
      -DCMAKE_CXX_FLAGS="$FP_FLAGS" -DCMAKE_C_FLAGS="$FP_FLAGS"
    )
    ;;
  ios|iossim)
    # The simulator slice is universal: Flutter builds every simulator architecture.
    SYSROOT=iphoneos; ARCHS=arm64
    [[ "$TARGET" == iossim ]] && { SYSROOT=iphonesimulator; ARCHS="arm64;x86_64"; }
    EXTRA=(
      -DCMAKE_SYSTEM_NAME=iOS
      -DCMAKE_OSX_SYSROOT="$SYSROOT"
      -DCMAKE_OSX_ARCHITECTURES="$ARCHS"
      -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0
      -DCMAKE_CXX_FLAGS="$FP_FLAGS" -DCMAKE_C_FLAGS="$FP_FLAGS"
      -DCMAKE_MACOSX_BUNDLE=OFF
    )
    ;;
  windows)
    # Run from an MSVC developer shell (CI: ilammy/msvc-dev-cmd). Force cl so a MinGW gcc on PATH
    # is never picked up.
    EXTRA=(-DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl
           -DCMAKE_CXX_FLAGS="/fp:precise /EHsc" -DCMAKE_C_FLAGS="/fp:precise")
    ;;
  *) echo "unknown target: $TARGET" >&2; exit 2 ;;
esac

PATCHES=("$ROOT"/third_party/patches/occt/*.patch)

# Everything that determines the build output, without machine-specific paths.
recipe() {
  echo "occt $OCCT_TAG $OCCT_COMMIT"
  echo "target $TARGET"
  if [[ "$TARGET" == android-* ]]; then echo "ndk $ANDROID_NDK_VERSION"; fi
  # Literal replacement: Windows paths hold backslashes, which sed would read as escapes.
  local opt
  # Without the line ends, which differ in a Windows checkout.
  for opt in "${PATCHES[@]}"; do echo "patch $(basename "$opt") $(tr -d '\r' < "$opt" | git hash-object --stdin)"; done
  for opt in "${COMMON[@]}" "${EXTRA[@]}"; do
    opt="${opt//"$INSTALL"/<install>}"
    if [[ -n "${ANDROID_NDK_HOME:-}" ]]; then opt="${opt//"$ANDROID_NDK_HOME"/<ndk>}"; fi
    printf '%s\n' "$opt"
  done
}
if [[ $PRINT -eq 1 ]]; then
  recipe
  exit 0
fi

STAMP="$INSTALL/.aiocad-stamp"
WANT_STAMP="$(recipe)"
if [[ "$TARGET" == android-* ]]; then
  # A different NDK build means a different libc++: rebuild.
  WANT_STAMP+=$'\n'"ndk-installed $(sed -n 's/^Pkg.Revision *= *//p' "$ANDROID_NDK_HOME/source.properties")"
fi
if [[ $CLEAN -eq 0 && -f "$STAMP" && "$(cat "$STAMP")" == "$WANT_STAMP" ]]; then
  echo "OCCT $OCCT_TAG for $TARGET is up to date: $INSTALL"
  exit 0
fi

# --- source ---------------------------------------------------------------
BUNDLED="$ROOT/third_party/source/occt"  # in a release's source archive (tools/make_source_archive.sh)
if [[ -d "$BUNDLED" && ! -d "$SRC/.git" ]]; then
  mkdir -p "$SRC"
  cp -a "$BUNDLED/." "$SRC/"
  git -C "$SRC" init -q
  git -C "$SRC" add -Af
  git -C "$SRC" -c user.name=build -c user.email=build@localhost commit -qm "OCCT $OCCT_TAG"
elif [[ ! -d "$SRC/.git" ]]; then
  mkdir -p "$DEPS/src"
  GIT_LFS_SKIP_SMUDGE=1 git clone --depth 1 --branch "$OCCT_TAG" "$OCCT_REPO" "$SRC"
fi
HAVE="$(git -C "$SRC" rev-parse HEAD)"
if [[ ! -d "$BUNDLED" && "$HAVE" != "$OCCT_COMMIT" ]]; then
  echo "OCCT checkout at $HAVE, expected $OCCT_COMMIT ($OCCT_TAG)" >&2
  exit 1
fi

git -C "$SRC" -c core.autocrlf=false checkout -q --force HEAD -- .
for p in "${PATCHES[@]}"; do
  tr -d '\r' < "$p" | git -C "$SRC" apply --whitespace=nowarn --ignore-whitespace -
done

rm -rf "$BUILD" "$INSTALL"
mkdir -p "$BUILD"

START=$(date +%s)
cmake -S "$SRC" -B "$BUILD" "${COMMON[@]}" "${EXTRA[@]}"
cmake --build "$BUILD" --parallel "$JOBS"
cmake --install "$BUILD" --strip
END=$(date +%s)

echo "$WANT_STAMP" > "$STAMP"
SIZE="$(du -sh "$INSTALL/lib" | cut -f1)"
echo "OCCT $OCCT_TAG for $TARGET built in $(( (END-START)/60 )) min; libs: $SIZE -> $INSTALL"
# Keep the build tree small for caches: object files are not needed after install.
rm -rf "$BUILD"
