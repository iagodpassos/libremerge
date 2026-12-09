#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Put the Finder extension in LibreMerge.app (Contents/PlugIns) and sign
# both ad hoc, the extension with its sandbox first: the system loads no
# extension without it, and the app's signature covers the extension as it
# is. The app is signed once its executable is there; a release signs them
# again (packaging/make_dmg.sh).
set -euo pipefail
EXTENSION="$1"
APP="$2"
ENTITLEMENTS="$3"
PLUGINS="$APP/Contents/PlugIns"
mkdir -p "$PLUGINS"
rm -rf "$PLUGINS/$(basename "$EXTENSION")"
cp -R "$EXTENSION" "$PLUGINS/"
codesign --force -s - --entitlements "$ENTITLEMENTS" "$PLUGINS/$(basename "$EXTENSION")"
EXECUTABLE="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$APP/Contents/Info.plist" 2>/dev/null || true)"
if [ -n "$EXECUTABLE" ] && [ -f "$APP/Contents/MacOS/$EXECUTABLE" ]; then
  codesign --force -s - "$APP"
fi
