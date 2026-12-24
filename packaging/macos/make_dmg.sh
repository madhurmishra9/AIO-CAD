#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Makes a disk image with the Mac app. With a Developer ID it is signed and notarised; without one it is signed
# only for the sake of running at all, and macOS asks the person to allow it in System Settings.
#
# Usage: packaging/macos/make_dmg.sh AIO-CAD.app OUT.dmg
# From the environment (docs/RELEASING.md), all or none:
#   MACOS_IDENTITY         "Developer ID Application: … (TEAMID)", in the keychain
#   NOTARY_KEY, NOTARY_KEY_ID, NOTARY_ISSUER   an App Store Connect key: a file, its id, and the issuer
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP="$1"; OUT="$2"
ENTITLEMENTS="$HERE/../../app/macos/Runner/Release.entitlements"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT

cp -R "$APP" "$WORK/"
APP="$WORK/$(basename "$APP")"
if [[ -n "${MACOS_IDENTITY:-}" ]]; then
  SIGN=(codesign --force --timestamp --options runtime --sign "$MACOS_IDENTITY")
else
  echo "No MACOS_IDENTITY: signing without an identity" >&2
  SIGN=(codesign --force --sign -)
fi
# From the inside out: the frameworks first, then the app with its entitlements.
find "$APP/Contents/Frameworks" -maxdepth 1 \( -name '*.framework' -o -name '*.dylib' \) -print0 |
  while IFS= read -r -d '' f; do "${SIGN[@]}" "$f"; done
"${SIGN[@]}" --entitlements "$ENTITLEMENTS" "$APP"
codesign --verify --deep --strict "$APP"

ln -s /Applications "$WORK/Applications"
hdiutil create -volname AIO-CAD -srcfolder "$WORK" -fs HFS+ -format UDZO -ov "$OUT"
if [[ -n "${MACOS_IDENTITY:-}" ]]; then
  codesign --force --timestamp --sign "$MACOS_IDENTITY" "$OUT"
  xcrun notarytool submit "$OUT" --key "$NOTARY_KEY" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER" --wait
  xcrun stapler staple "$OUT"
fi
ls -lh "$OUT"
