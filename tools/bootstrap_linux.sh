#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Install the Linux dev toolchain for AIO-CAD into ~/.aiocad-sdk (idempotent).
#   - system packages (clang/libc++, GTK, Mesa Vulkan, Xvfb) via apt, if run as root or with sudo
#   - Flutter SDK (version from third_party/versions.env)
#   - Android cmdline-tools, platform, build-tools, NDK, CMake
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck disable=SC1091
source "$ROOT/third_party/versions.env"
SDK="${AIOCAD_SDK:-$HOME/.aiocad-sdk}"
mkdir -p "$SDK"

if command -v apt-get >/dev/null; then
  SUDO=""; [[ $EUID -ne 0 ]] && SUDO="sudo"
  $SUDO apt-get update -qq
  $SUDO env DEBIAN_FRONTEND=noninteractive apt-get install -y -qq \
    clang lld ninja-build cmake pkg-config libc++-dev libc++abi-dev libgtk-3-dev xvfb \
    mesa-vulkan-drivers libvulkan-dev libegl-dev libgles-dev libx11-dev libclang-dev unzip curl git
fi

if [[ ! -x "$SDK/flutter/bin/flutter" ]]; then
  curl -fsSL -o "$SDK/flutter.tar.xz" \
    "https://storage.googleapis.com/flutter_infra_release/releases/stable/linux/flutter_linux_${FLUTTER_VERSION}-stable.tar.xz"
  tar xf "$SDK/flutter.tar.xz" -C "$SDK" && rm "$SDK/flutter.tar.xz"
fi
"$SDK/flutter/bin/flutter" --disable-analytics >/dev/null 2>&1 || true

ANDROID_HOME="$SDK/android"
SM="$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager"
if [[ ! -x "$SM" ]]; then
  CLT=commandlinetools-linux-17093898_latest.zip
  curl -fsSL -o "$SDK/clt.zip" "https://dl.google.com/android/repository/$CLT"
  mkdir -p "$ANDROID_HOME/cmdline-tools"
  unzip -q "$SDK/clt.zip" -d "$ANDROID_HOME/cmdline-tools" && rm "$SDK/clt.zip"
  mv "$ANDROID_HOME/cmdline-tools/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"
fi
yes | "$SM" --licenses >/dev/null 2>&1 || true
"$SM" --install "platform-tools" "platforms;android-36" "build-tools;36.0.0" \
  "ndk;$ANDROID_NDK_VERSION" "cmake;3.22.1" >/dev/null
"$SDK/flutter/bin/flutter" config --android-sdk "$ANDROID_HOME" >/dev/null

cat <<MSG
Toolchain ready. Add to your shell:
  export PATH=$SDK/flutter/bin:\$PATH
  export ANDROID_HOME=$ANDROID_HOME
  export ANDROID_NDK_HOME=$ANDROID_HOME/ndk/$ANDROID_NDK_VERSION
MSG
