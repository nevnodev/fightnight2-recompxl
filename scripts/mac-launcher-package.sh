#!/bin/bash
# The Mac launcher's zip for the Mac update feed: scripts/mac-launcher-package.sh VERSION [FEED]
# FEED: the feed file built in (url and key lines), by default launcher/FightNight2-updates-mac.txt. The zip is named
# FightNight2Launcher-mac-VERSION.zip, as the launcher compares it with its own version.
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION="${1:?usage: $0 VERSION [FEED]}"
FEED="${2:-$PWD/launcher/FightNight2-updates-mac.txt}"
OUT=out/launcher-mac-release
cmake -S sdk/launcher -B "$OUT" -G Ninja -DCMAKE_BUILD_TYPE=Release -DLAUNCHER_MAC=ON -DLAUNCHER_GAME="$PWD/launcher" \
    -DLAUNCHER_FEED_FILE="$FEED" -DLAUNCHER_VERSION="$VERSION" "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64" -Wno-dev >/dev/null
cmake --build "$OUT"
codesign -s - --force --deep "$OUT/FightNight2Launcher.app"
ZIP="$PWD/FightNight2Launcher-mac-$VERSION.zip"
rm -f "$ZIP"
(cd "$OUT" && ditto -c -k --keepParent FightNight2Launcher.app "$ZIP")
echo "$ZIP $(stat -f %z "$ZIP") $(shasum -a 256 "$ZIP" | cut -d' ' -f1)"
