#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Archives the iOS app and signs it for the App Store, with an App Store Connect key that may make certificates
# (role Admin). Run it after `flutter build ios --release --no-codesign`.
#
# Usage: TEAM=… KEY_ID=… ISSUER=… packaging/ios/make_ipa.sh OUT.ipa     (the key itself: $RUNNER_TEMP/store.p8)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$1"; mkdir -p "$(dirname "$OUT")"; OUT="$(cd "$(dirname "$OUT")" && pwd)/$(basename "$OUT")"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
AUTH=(-allowProvisioningUpdates -authenticationKeyPath "$RUNNER_TEMP/store.p8" -authenticationKeyID "$KEY_ID"
  -authenticationKeyIssuerID "$ISSUER")

xcodebuild archive -quiet -workspace "$ROOT/app/ios/Runner.xcworkspace" -scheme Runner -configuration Release \
  -destination 'generic/platform=iOS' -archivePath "$WORK/AIO-CAD.xcarchive" "${AUTH[@]}" \
  DEVELOPMENT_TEAM="$TEAM" CODE_SIGN_STYLE=Automatic
cat > "$WORK/options.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>method</key><string>app-store-connect</string>
  <key>destination</key><string>export</string>
  <key>teamID</key><string>$TEAM</string>
  <key>signingStyle</key><string>automatic</string>
</dict></plist>
PLIST
xcodebuild -exportArchive -archivePath "$WORK/AIO-CAD.xcarchive" -exportOptionsPlist "$WORK/options.plist" \
  -exportPath "$WORK/out" "${AUTH[@]}"
mv "$WORK"/out/*.ipa "$OUT"
ls -lh "$OUT"
