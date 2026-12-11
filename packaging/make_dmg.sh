#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build a distributable LibreMerge.dmg (macOS).
#
# - Release build of the app
# - macdeployqt bundles Qt frameworks and the Poco/ICU dylibs into the app
# - code signing: Developer ID identity when available, ad-hoc otherwise
#   (ad-hoc runs fine locally, but Gatekeeper warns on other Macs)
# - hdiutil builds a compressed dmg with an /Applications shortcut
# - with a Developer ID, the dmg is signed too, and the app and the dmg are
#   notarized and stapled when LIBREMERGE_NOTARY_ITEM names a 1Password
#   login item (the Apple ID as username, an app-specific password as
#   password; its vault in LIBREMERGE_NOTARY_VAULT when the name is not
#   unique)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="1.8.0"
DMG="$ROOT/LibreMerge-$VERSION.dmg"

# Universal (arm64 + x86_64) toolchain: official Qt + ICU/Poco/libarchive
# built by packaging/build_deps.sh. Its floor is Qt 6.12's, macOS 14.4.
# Falls back to the Homebrew toolchain (arm64-only, host-OS floor) when
# deps/ is absent.
QT_DEPS="$ROOT/deps/qt/6.12.0/macos"
if [ -d "$QT_DEPS" ] && [ -d "$ROOT/deps/icu" ] && [ -d "$ROOT/deps/poco" ] \
    && [ -d "$ROOT/deps/libarchive" ]; then
  echo "==> Release build (universal, macOS 14.4+)"
  BUILD="$ROOT/build-universal"
  QT_BIN="$QT_DEPS/bin"
  QT_TRANSLATIONS="$QT_DEPS/translations"
  cmake -S "$ROOT" -B "$BUILD" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
    -DCMAKE_PREFIX_PATH="$QT_DEPS;$ROOT/deps/icu;$ROOT/deps/poco;$ROOT/deps/libarchive" \
    -DCMAKE_DISABLE_FIND_PACKAGE_GTest=ON > /dev/null
else
  echo "==> Release build (Homebrew toolchain, arm64-only)"
  # a folder of its own: macdeployqt deploys in place, and a qt.conf left
  # in the development build's bundle would send that build's Qt looking
  # for its plugins and translations inside it
  BUILD="$ROOT/build-dmg"
  QT_BIN="$(brew --prefix qt)/bin"
  QT_TRANSLATIONS="$(brew --prefix)/share/qt/translations"
  cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release > /dev/null
fi
cmake --build "$BUILD" --target LibreMerge

APP="$BUILD/app/LibreMerge.app"

echo "==> Bundling frameworks (macdeployqt)"
# the SVG and PDF image plugins: macdeployqt leaves them out unless the
# application links QtSvg and QtPdf, which it does not (the images read
# through the plugins). In place first, then deployed with what they need
QT_PLUGINS="$("$QT_BIN/qmake" -query QT_INSTALL_PLUGINS 2> /dev/null || true)"
[ -n "$QT_PLUGINS" ] || QT_PLUGINS="$(dirname "$QT_BIN")/plugins"
mkdir -p "$APP/Contents/PlugIns/imageformats"
extra=()
for plugin in libqsvg.dylib libqpdf.dylib; do
  cp -f "$QT_PLUGINS/imageformats/$plugin" "$APP/Contents/PlugIns/imageformats/"
  extra+=("-executable=$APP/Contents/PlugIns/imageformats/$plugin")
done
"$QT_BIN/macdeployqt" "$APP" -always-overwrite "${extra[@]}"

echo "==> Slimming the bundle (unused Qt modules)"
FRAMEWORKS="$APP/Contents/Frameworks"
PLUGINS="$APP/Contents/PlugIns"
# modules LibreMerge does not use, pulled in transitively via plugins
for fw in QtVirtualKeyboard QtVirtualKeyboardQml QtVirtualKeyboardSettings \
          QtQml QtQmlMeta QtQmlModels QtQmlWorkerScript QtQuick \
          QtOpenGL; do
  rm -rf "$FRAMEWORKS/$fw.framework"
done
rm -rf "$PLUGINS/virtualkeyboard" "$PLUGINS/qmltooling" \
  "$PLUGINS/platforminputcontexts" "$PLUGINS/networkinformation" \
  "$PLUGINS/tls" "$PLUGINS/iconengines/libqsvgicon.dylib"
rmdir "$PLUGINS/iconengines" 2> /dev/null || true
# QtSvg and QtPdf (with the QtNetwork it links) and their image plugins
# stay: the image comparison opens .svg and .pdf files
for need in imageformats/libqsvg.dylib imageformats/libqpdf.dylib; do
  if [ ! -f "$PLUGINS/$need" ]; then
    echo "    ERROR: $need is missing from the bundle" >&2
    exit 1
  fi
done
for fw in QtSvg QtPdf QtNetwork; do
  if [ ! -d "$FRAMEWORKS/$fw.framework" ]; then
    echo "    ERROR: $fw.framework is missing from the bundle" >&2
    exit 1
  fi
done

# fail loudly if a remaining binary still wants a removed framework
while read -r binary; do
  for dep in $(otool -L "$binary" | awk '/@rpath\/Qt.*\.framework/ {print $1}'); do
    fw="$(echo "$dep" | sed -E 's|@rpath/(Qt[^.]*)\.framework.*|\1|')"
    if [ ! -d "$FRAMEWORKS/$fw.framework" ]; then
      echo "    ERROR: $(basename "$binary") still needs removed $fw" >&2
      exit 1
    fi
  done
done < <(find "$PLUGINS" -name '*.dylib'; echo "$APP/Contents/MacOS/LibreMerge")

echo "==> Bundling Qt's own translations"
# LibreMerge's strings are compiled into the binary, but Qt's own (dialog
# buttons, text-field context menus, the application menu) come from
# qtbase_<lang>.qm, which macdeployqt does not copy: without it the 0.9.4
# dmg showed "Cancel" and "Paste" in English to pt-BR users. Ship the
# catalog for every language the app is translated to, and point qt.conf
# at it (the default would be Contents/translations).
mkdir -p "$APP/Contents/Resources/translations"
for ts in "$ROOT"/app/i18n/libremerge_*.ts; do
  lang="$(basename "$ts" .ts)"
  lang="${lang#libremerge_}"
  qm="$QT_TRANSLATIONS/qtbase_$lang.qm"
  if [ ! -f "$qm" ]; then
    echo "    ERROR: $qm not found" >&2
    exit 1
  fi
  cp "$qm" "$APP/Contents/Resources/translations/"
  echo "    qtbase_$lang.qm"
done
grep -q '^Translations' "$APP/Contents/Resources/qt.conf" \
  || echo "Translations = Resources/translations" >> "$APP/Contents/Resources/qt.conf"

echo "==> Signing"
IDENTITY="$(security find-identity -v -p codesigning 2>/dev/null \
  | awk -F '"' '/Developer ID Application/ {print $2; exit}')"
# the Tree-sitter grammar modules sit among the resources, where --deep
# does not look: signed first, with the identity of the rest. --deep then
# signs the Finder extension (Contents/PlugIns) without its sandbox, which
# the system loads no extension without: it is signed again with it, and
# the app last without --deep, its signature covering the extension as it
# is then
shopt -s nullglob
GRAMMARS=("$APP"/Contents/Resources/TreeSitterGrammars/*.so)
shopt -u nullglob
EXTENSION="$APP/Contents/PlugIns/LibreMergeFinder.appex"
if [ ! -d "$EXTENSION" ]; then
  echo "    ERROR: $EXTENSION not found" >&2
  exit 1
fi
# a ticket an earlier run stapled, of the signature about to be replaced
rm -f "$APP/Contents/CodeResources"
if [ -n "$IDENTITY" ]; then
  echo "    using identity: $IDENTITY"
  # notarization takes signatures with a secure timestamp only
  SIGN=(--force --options runtime --timestamp -s "$IDENTITY")
else
  echo "    no Developer ID found - ad-hoc signature"
  SIGN=(--force -s -)
fi
if [ ${#GRAMMARS[@]} -gt 0 ]; then
  codesign "${SIGN[@]}" "${GRAMMARS[@]}"
fi
codesign "${SIGN[@]}" --deep "$APP"
codesign "${SIGN[@]}" --entitlements "$ROOT/app/finder/FinderSync.entitlements" "$EXTENSION"
codesign "${SIGN[@]}" "$APP"
codesign --verify --deep "$APP"
if ! codesign -d --entitlements - "$EXTENSION" 2>/dev/null | grep -q com.apple.security.app-sandbox; then
  echo "    ERROR: the Finder extension lost its sandbox" >&2
  exit 1
fi

# submits $1 to Apple's notary service and waits for it; Apple's log on a
# refusal
notarize() {
  local result status submission
  result="$(xcrun notarytool submit "$1" "${NOTARY[@]}" --wait --timeout 30m --output-format plist)" || true
  status="$(printf '%s' "$result" | plutil -extract status raw -o - - 2>/dev/null)" || status=""
  submission="$(printf '%s' "$result" | plutil -extract id raw -o - - 2>/dev/null)" || submission=""
  if [ "$status" != "Accepted" ]; then
    echo "    ERROR: notarization ${status:-failed}" >&2
    if [ -n "$submission" ]; then
      xcrun notarytool log "$submission" "${NOTARY[@]}" >&2 || true
    fi
    exit 1
  fi
  echo "    accepted: $submission"
}

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
NOTARIZE=0
if [ -n "$IDENTITY" ] && [ -n "${LIBREMERGE_NOTARY_ITEM:-}" ]; then
  NOTARIZE=1
  # the Developer ID certificate's name ends with the team ID
  TEAM_RE='\(([A-Z0-9]{10})\)$'
  if [[ ! "$IDENTITY" =~ $TEAM_RE ]]; then
    echo "    ERROR: no team ID in \"$IDENTITY\"" >&2
    exit 1
  fi
  TEAM_ID="${BASH_REMATCH[1]}"
  # one 1Password read, the values kept in variables only (a here-string
  # would put them in a temporary file in bash 3.2). notarytool takes the
  # app-specific password on its command line only
  OP_ARGS=(item get "$LIBREMERGE_NOTARY_ITEM" --fields label=username,label=password --reveal)
  if [ -n "${LIBREMERGE_NOTARY_VAULT:-}" ]; then
    OP_ARGS+=(--vault "$LIBREMERGE_NOTARY_VAULT")
  fi
  CREDENTIALS="$(op "${OP_ARGS[@]}")"
  APPLE_ID="${CREDENTIALS%%,*}"
  NOTARY_PASSWORD="${CREDENTIALS#*,}"
  unset CREDENTIALS
  if [[ "$APPLE_ID" != *@* || -z "$NOTARY_PASSWORD" || "$NOTARY_PASSWORD" == *,* ]]; then
    echo "    ERROR: $LIBREMERGE_NOTARY_ITEM needs the Apple ID as username and the app-specific password as password" >&2
    exit 1
  fi
  NOTARY=(--apple-id "$APPLE_ID" --team-id "$TEAM_ID" --password "$NOTARY_PASSWORD")
  # the app first, its ticket stapled to it: the app copied out of the dmg,
  # as Homebrew installs it, then opens offline as well
  echo "==> Notarizing the app"
  ditto -c -k --keepParent "$APP" "$WORK/LibreMerge.zip"
  notarize "$WORK/LibreMerge.zip"
  rm -f "$WORK/LibreMerge.zip"
  xcrun stapler staple "$APP"
fi

echo "==> Building dmg"
STAGING="$WORK/staging"
mkdir "$STAGING"
cp -R "$APP" "$STAGING/"
ln -s /Applications "$STAGING/Applications"
rm -f "$DMG"
hdiutil create -volname "LibreMerge $VERSION" -srcfolder "$STAGING" \
  -ov -format UDZO "$DMG" > /dev/null

if [ -n "$IDENTITY" ]; then
  echo "==> Signing dmg"
  codesign --force --timestamp -s "$IDENTITY" "$DMG"
  if [ "$NOTARIZE" = 1 ]; then
    echo "==> Notarizing the dmg"
    notarize "$DMG"
    unset NOTARY NOTARY_PASSWORD
    xcrun stapler staple "$DMG"
    spctl -a -t open --context context:primary-signature -v "$DMG"
  else
    echo "    LIBREMERGE_NOTARY_ITEM not set - signed, not notarized"
  fi
fi

echo "==> Done: $DMG"
