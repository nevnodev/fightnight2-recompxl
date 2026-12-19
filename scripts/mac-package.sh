#!/bin/bash
# [FEED=updates.txt] mac-package.sh VERSION [OUT.zip]: the built FightNight2.app with its version set (CFBundleShortVersionString, what
# the app's update check compares with the feed's), signed ad hoc again, zipped. The zip goes in the Mac feed folder
# (updates/mac/ on the server), signed there with sdk/launcher/tools/feed_sign.py sign KEY FOLDER --version VERSION
# --package <zip name>.
set -e
cd "$(dirname "$0")/.."
V=${1:?version}
OUT=${2:-$PWD/out/FightNight2-mac-$V.zip}
APP=out/build/mac-release/FightNight2.app
W=$(mktemp -d)
ditto "$APP" "$W/FightNight2.app"
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $V" "$W/FightNight2.app/Contents/Info.plist"
# the feed the app checks (url and key lines), when FEED names a file: carried in the bundle, so a player needs none
[ -n "$FEED" ] && cp "$FEED" "$W/FightNight2.app/Contents/Resources/FightNight2-updates.txt"
codesign --force --deep --sign - "$W/FightNight2.app" >/dev/null 2>&1
codesign -v "$W/FightNight2.app"
rm -f "$OUT"
ditto -c -k --keepParent "$W/FightNight2.app" "$OUT"
rm -rf "$W"
echo "$OUT $(stat -f %z "$OUT") $(shasum -a 256 "$OUT" | cut -d' ' -f1)"
