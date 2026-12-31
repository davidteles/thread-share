#!/bin/sh
# Builds "build/Thread Share.app". It is signed for this Mac only, not notarized by Apple.
set -eu
cd "$(dirname "$0")/.."
app="build/Thread Share.app"

swift build -c release --product ThreadShareApp
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp .build/release/ThreadShareApp "$app/Contents/MacOS/"
sed "s/>VERSION</>$(cat VERSION)</" mac/Info.plist >"$app/Contents/Info.plist"
swift scripts/make-icon.swift build/AppIcon.iconset
iconutil -c icns build/AppIcon.iconset -o "$app/Contents/Resources/AppIcon.icns"
codesign --force --options runtime --sign - "$app"
echo "Built $app"
