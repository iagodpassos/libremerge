#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build LibreMerge-<version>-arm64.dmg and LibreMerge-<version>-x86_64.dmg.
# --universal makes the original LibreMerge-<version>.dmg instead.
# --native also works with the single-architecture Homebrew toolchain.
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
VERSION="1.10.0"
usage() {
  echo "Usage: $0 [--universal | --native]"
  echo "  default      separate arm64 and x86_64 disk images"
  echo "  --universal  one disk image for both architectures"
  echo "  --native     only the build host's architecture (also works with Homebrew)"
}
if [ "$#" -gt 1 ]; then usage >&2; exit 2; fi
case "${1:-}" in
  "")          ARCHS=(arm64 x86_64); BUNDLE_NEEDS_DEPS=1 ;;
  --universal) ARCHS=(universal); BUNDLE_NEEDS_DEPS=1 ;;
  --native)    ARCHS=("$(uname -m)") ;;
  -h|--help)   usage; exit 0 ;;
  *)           usage >&2; exit 2 ;;
esac

# Compile and deploy Qt once. Keep the build tree intact for incremental builds.
source "$ROOT/packaging/mac_bundle.sh"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/libremerge-dmg.XXXXXXXX")"
trap 'rm -rf "$WORK"' EXIT

# Stage both apps before signing or submitting either one. ditto thins all
# Mach-O files in the copy, including frameworks, plugins, the Finder
# extension and the grammar modules under Resources.
for arch in "${ARCHS[@]}"; do
  echo "==> Staging $arch"
  STAGING="$WORK/$arch"
  mkdir "$STAGING"
  if [ "$arch" = universal ]; then
    ditto "$APP" "$STAGING/LibreMerge.app"
  else
    ditto --arch "$arch" "$APP" "$STAGING/LibreMerge.app"
  fi
  ln -s /Applications "$STAGING/Applications"
done

# Check the source list so a missing slice cannot silently drop a file.
find "$APP" -type f -print0 > "$WORK/files"
while IFS= read -r -d '' binary; do
  case "$(file -b "$binary")" in
    Mach-O*) ;;
    *) continue ;;
  esac
  for arch in "${ARCHS[@]}"; do
    copy="$WORK/$arch/LibreMerge.app/${binary#"$APP"/}"
    actual="$(lipo -archs "$copy")"
    case "$actual" in
      "x86_64 arm64"|"arm64 x86_64") actual=universal ;;
    esac
    if [ "$actual" != "$arch" ]; then
      echo "    ERROR: expected $arch, got $actual in $copy" >&2
      exit 1
    fi
  done
done < "$WORK/files"

IDENTITY="$(security find-identity -v -p codesigning 2>/dev/null \
  | awk -F '"' '/Developer ID Application/ {print $2; exit}')"
if [ -n "$IDENTITY" ]; then
  echo "    using identity: $IDENTITY"
  # notarization takes signatures with a secure timestamp only
  SIGN=(--force --options runtime --timestamp -s "$IDENTITY")
else
  echo "    no Developer ID found - ad-hoc signature"
  SIGN=(--force -s -)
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
fi

for arch in "${ARCHS[@]}"; do
  STAGING="$WORK/$arch"
  APP="$STAGING/LibreMerge.app"
  DMG="$WORK/LibreMerge-$VERSION-$arch.dmg"
  if [ "$arch" = universal ]; then
    DMG="$WORK/LibreMerge-$VERSION.dmg"
  fi
  echo "==> Signing $arch"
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
  if [ ${#GRAMMARS[@]} -gt 0 ]; then
    codesign "${SIGN[@]}" "${GRAMMARS[@]}"
  fi
  codesign "${SIGN[@]}" --deep "$APP"
  codesign "${SIGN[@]}" --entitlements "$ROOT/app/finder/FinderSync.entitlements" "$EXTENSION"
  codesign "${SIGN[@]}" "$APP"
  codesign --verify --deep --strict "$APP"
  if ! codesign -d --entitlements - "$EXTENSION" 2>/dev/null | grep -q com.apple.security.app-sandbox; then
    echo "    ERROR: the Finder extension lost its sandbox" >&2
    exit 1
  fi

  if [ "$NOTARIZE" = 1 ]; then
    # the app first, its ticket stapled to it: the app copied out of the dmg,
    # as Homebrew installs it, then opens offline as well
    echo "==> Notarizing the app"
    ditto -c -k --keepParent "$APP" "$WORK/LibreMerge.zip"
    notarize "$WORK/LibreMerge.zip"
    rm -f "$WORK/LibreMerge.zip"
    xcrun stapler staple "$APP"
  fi

  echo "==> Building $arch dmg"
  hdiutil create -volname "LibreMerge $VERSION" -srcfolder "$STAGING" \
    -ov -format UDZO "$DMG" > /dev/null

  if [ -n "$IDENTITY" ]; then
    echo "==> Signing dmg"
    codesign --force --timestamp -s "$IDENTITY" "$DMG"
    if [ "$NOTARIZE" = 1 ]; then
      echo "==> Notarizing the dmg"
      notarize "$DMG"
      xcrun stapler staple "$DMG"
      spctl -a -t open --context context:primary-signature -v "$DMG"
    else
      echo "    LIBREMERGE_NOTARY_ITEM not set - signed, not notarized"
    fi
  fi
done
unset NOTARY NOTARY_PASSWORD

# Publish only after all requested images passed their checks.
for dmg in "$WORK"/*.dmg; do
  mv -f "$dmg" "$ROOT/"
  echo "==> Done: $ROOT/${dmg##*/}"
done
