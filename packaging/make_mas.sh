#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the Mac App Store package of LibreMerge (macOS).
#
# - the app with Qt in it (mac_bundle.sh), in build-mas, the Qt of
#   macdeployqt -appstore-compliant; deps/ is a must, the store taking the
#   universal build. The same app as the dmg's: in the App Sandbox it takes
#   the sandbox's way to the user's files (app/SandboxAccess.cpp)
# - Info.plist: the category and the export answer the store asks for,
#   CFBundleVersion as the build number, the app's and the extension's the
#   same: LIBREMERGE_MAS_BUILD, or the date and time, above every one sent
#   before; LMAppGroup, the app group the app and the Finder extension
#   share the menu's options through
# - signed with the Apple Distribution identity, the provisioning profiles
#   embedded, found by name in ~/Library/MobileDevice/Provisioning Profiles
#   ("LibreMerge App Store", "LibreMerge Finder Extension App Store"), the
#   entitlements of packaging/appstore with the team filled in
# - an installer package signed with the Mac Installer Distribution
#   identity, for Transporter to send to App Store Connect
# - no container migration manifest: macOS moves what one names (the
#   options of the dmg's or Homebrew's LibreMerge) into the container,
#   leaving that LibreMerge with none; the store's starts with its own, the
#   options of the other brought over by Options > Export and Import
# - LIBREMERGE_MAS_ADHOC=1: to try the sandbox on this Mac, signed ad hoc
#   with the sandbox but no profile, team or app group, and no package (an
#   App Store signature runs only once the store installed it). A bundle
#   of its own (org.libremerge.LibreMerge.sandboxtest, no libremerge:// URL,
#   no Finder extension), so that the try leaves the real container, the
#   real Finder menu and its URL alone
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ADHOC="${LIBREMERGE_MAS_ADHOC:-0}"

BUNDLE_BUILD="$ROOT/build-mas"
BUNDLE_DEPLOY_ARGS=(-appstore-compliant)
BUNDLE_NEEDS_DEPS=1
source "$ROOT/packaging/mac_bundle.sh"

VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$APP/Contents/Info.plist")"
EXTENSION="$APP/Contents/PlugIns/LibreMergeFinder.appex"
if [ ! -d "$EXTENSION" ]; then
  echo "    ERROR: $EXTENSION not found" >&2
  exit 1
fi
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "==> Info.plist for the store"
# three integers, as the store wants them, growing with every build
if [ -n "${LIBREMERGE_MAS_BUILD:-}" ]; then
  BUILD_NUMBER="$LIBREMERGE_MAS_BUILD"
else
  BUILD_NUMBER="$(date +%Y).$((10#$(date +%m%d))).$((10#$(date +%H%M)))"
fi
for plist in "$APP/Contents/Info.plist" "$EXTENSION/Contents/Info.plist"; do
  /usr/libexec/PlistBuddy -c "Set :CFBundleVersion $BUILD_NUMBER" "$plist"
done
INFO="$APP/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Delete :LSApplicationCategoryType" "$INFO" 2> /dev/null || true
/usr/libexec/PlistBuddy -c "Add :LSApplicationCategoryType string public.app-category.developer-tools" "$INFO"
/usr/libexec/PlistBuddy -c "Delete :ITSAppUsesNonExemptEncryption" "$INFO" 2> /dev/null || true
/usr/libexec/PlistBuddy -c "Add :ITSAppUsesNonExemptEncryption bool false" "$INFO"
echo "    $VERSION ($BUILD_NUMBER)"

if [ "$ADHOC" = 1 ]; then
  /usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier org.libremerge.LibreMerge.sandboxtest" "$INFO"
  /usr/libexec/PlistBuddy -c "Delete :CFBundleURLTypes" "$INFO" 2> /dev/null || true
  rm -rf "$EXTENSION"
  echo "    ad hoc: org.libremerge.LibreMerge.sandboxtest, no URL, no Finder extension"
fi

echo "==> Entitlements and profiles"
APP_ENTITLEMENTS="$WORK/LibreMerge.entitlements"
EXTENSION_ENTITLEMENTS="$WORK/LibreMergeFinder.entitlements"
if [ "$ADHOC" = 1 ]; then
  SIGN=(--force -s -)
  for name in LibreMerge LibreMergeFinder; do
    out="$WORK/$name.entitlements"
    cp "$ROOT/packaging/appstore/$name.entitlements" "$out"
    for key in com.apple.application-identifier com.apple.developer.team-identifier \
        com.apple.security.application-groups; do
      /usr/libexec/PlistBuddy -c "Delete :$key" "$out"
    done
  done
  echo "    ad hoc: the sandbox only"
else
  IDENTITY="$(security find-identity -v -p codesigning 2> /dev/null \
    | awk -F '"' '/Apple Distribution/ {print $2; exit}')"
  INSTALLER="$(security find-identity -v 2> /dev/null \
    | awk -F '"' '/3rd Party Mac Developer Installer|Mac Installer Distribution/ {print $2; exit}')"
  if [ -z "$IDENTITY" ] || [ -z "$INSTALLER" ]; then
    echo "    ERROR: the Apple Distribution and Mac Installer Distribution identities are needed" >&2
    exit 1
  fi
  if [[ "$IDENTITY" =~ \(([A-Z0-9]{10})\)$ ]]; then
    TEAM_ID="${BASH_REMATCH[1]}"
  else
    echo "    ERROR: no team in \"$IDENTITY\"" >&2
    exit 1
  fi
  echo "    $IDENTITY"
  echo "    $INSTALLER"
  for name in LibreMerge LibreMergeFinder; do
    sed "s/@TEAM_ID@/$TEAM_ID/g" "$ROOT/packaging/appstore/$name.entitlements" \
      > "$WORK/$name.entitlements"
  done
  PROFILES="$HOME/Library/MobileDevice/Provisioning Profiles"
  # the profile of that name, of this team, not expired
  profile_named() {
    local file decoded
    for file in "$PROFILES"/*.provisionprofile; do
      [ -f "$file" ] || continue
      decoded="$WORK/profile.plist"
      security cms -D -i "$file" > "$decoded" 2> /dev/null || continue
      [ "$(plutil -extract Name raw -o - "$decoded")" = "$1" ] || continue
      [ "$(plutil -extract TeamIdentifier.0 raw -o - "$decoded")" = "$TEAM_ID" ] || continue
      local expires
      expires="$(plutil -extract ExpirationDate raw -o - "$decoded")"
      if [[ "$expires" < "$(date -u +%Y-%m-%dT%H:%M:%SZ)" ]]; then
        echo "    ERROR: the profile \"$1\" expired on $expires" >&2
        exit 1
      fi
      echo "$file"
      return 0
    done
    echo "    ERROR: no provisioning profile named \"$1\" in $PROFILES" >&2
    exit 1
  }
  APP_PROFILE="$(profile_named "LibreMerge App Store")"
  EXTENSION_PROFILE="$(profile_named "LibreMerge Finder Extension App Store")"
  # without the attributes a profile downloaded with a browser carries
  # (com.apple.quarantine among them, which App Store Connect refuses)
  cp -X "$APP_PROFILE" "$APP/Contents/embedded.provisionprofile"
  cp -X "$EXTENSION_PROFILE" "$EXTENSION/Contents/embedded.provisionprofile"
  SIGN=(--force -s "$IDENTITY")
  # the group the entitlements give both, for the menu's options
  for plist in "$APP/Contents/Info.plist" "$EXTENSION/Contents/Info.plist"; do
    /usr/libexec/PlistBuddy -c "Delete :LMAppGroup" "$plist" 2> /dev/null || true
    /usr/libexec/PlistBuddy -c "Add :LMAppGroup string $TEAM_ID.org.libremerge.LibreMerge" "$plist"
  done
fi

echo "==> Signing"
# no extended attributes in the bundle: App Store Connect refuses the
# package with a file in quarantine (ITMS-91109), and codesign one with
# Finder information
xattr -cr "$APP"
# inside out: the Tree-sitter grammar modules, the libraries and the
# frameworks with no entitlements, then the extension and the app with
# theirs (no --deep, which would sign the extension without its sandbox)
rm -f "$APP/Contents/CodeResources"
while read -r code; do
  codesign "${SIGN[@]}" "$code"
done < <(find "$APP/Contents/Resources" "$APP/Contents/Frameworks" "$APP/Contents/PlugIns" \
    \( -name '*.so' -o -name '*.dylib' \) -not -path '*.framework/*' -not -path '*.appex/*';
  find "$APP/Contents/Frameworks" -maxdepth 1 -name '*.framework')
SANDBOXED=("$APP")
if [ -d "$EXTENSION" ]; then
  codesign "${SIGN[@]}" --entitlements "$EXTENSION_ENTITLEMENTS" "$EXTENSION"
  SANDBOXED+=("$EXTENSION")
fi
codesign "${SIGN[@]}" --entitlements "$APP_ENTITLEMENTS" "$APP"
codesign --verify --deep --strict "$APP"
for code in "${SANDBOXED[@]}"; do
  if ! codesign -d --entitlements - "$code" 2> /dev/null | grep -q com.apple.security.app-sandbox; then
    echo "    ERROR: $(basename "$code") has no sandbox" >&2
    exit 1
  fi
done

if [ "$ADHOC" = 1 ]; then
  echo "==> Done (ad hoc, no package): $APP"
  exit 0
fi

echo "==> Building the installer package"
PKG="$BUILD/LibreMerge-$VERSION-$BUILD_NUMBER.pkg"
rm -f "$PKG"
productbuild --component "$APP" /Applications --sign "$INSTALLER" "$PKG" > /dev/null
pkgutil --check-signature "$PKG" | sed -n '1,3p'

echo "==> Done: $PKG"
echo "    send it to App Store Connect with Transporter"
