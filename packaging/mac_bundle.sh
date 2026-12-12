# SPDX-License-Identifier: GPL-3.0-or-later
# Builds LibreMerge.app for a macOS release and puts Qt and its libraries
# in it, unsigned: the dmg (make_dmg.sh) and the Mac App Store package
# (make_mas.sh) sign it each their way. Sourced, with ROOT set; sets BUILD
# and APP. Optional, set before sourcing it:
#   BUNDLE_BUILD        the build folder of the universal toolchain
#                       (build-universal)
#   BUNDLE_CMAKE_ARGS   more arguments for cmake (an array)
#   BUNDLE_DEPLOY_ARGS  more arguments for macdeployqt (an array)
#   BUNDLE_NEEDS_DEPS   1: no Homebrew fallback, deps/ is a must

# Universal (arm64 + x86_64) toolchain: official Qt + ICU/Poco/libarchive
# built by packaging/build_deps.sh. Its floor is Qt 6.12's, macOS 14.4.
# Falls back to the Homebrew toolchain (arm64-only, host-OS floor) when
# deps/ is absent.
QT_DEPS="$ROOT/deps/qt/6.12.0/macos"
if [ -z "${BUNDLE_CMAKE_ARGS+set}" ]; then
  BUNDLE_CMAKE_ARGS=()
fi
if [ -z "${BUNDLE_DEPLOY_ARGS+set}" ]; then
  BUNDLE_DEPLOY_ARGS=()
fi
if [ -d "$QT_DEPS" ] && [ -d "$ROOT/deps/icu" ] && [ -d "$ROOT/deps/poco" ] \
    && [ -d "$ROOT/deps/libarchive" ]; then
  echo "==> Release build (universal, macOS 14.4+)"
  BUILD="${BUNDLE_BUILD:-$ROOT/build-universal}"
  QT_BIN="$QT_DEPS/bin"
  QT_TRANSLATIONS="$QT_DEPS/translations"
  cmake -S "$ROOT" -B "$BUILD" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
    -DCMAKE_PREFIX_PATH="$QT_DEPS;$ROOT/deps/icu;$ROOT/deps/poco;$ROOT/deps/libarchive" \
    -DCMAKE_DISABLE_FIND_PACKAGE_GTest=ON \
    ${BUNDLE_CMAKE_ARGS[@]+"${BUNDLE_CMAKE_ARGS[@]}"} > /dev/null
elif [ "${BUNDLE_NEEDS_DEPS:-0}" = 1 ]; then
  echo "    ERROR: deps/ is missing (packaging/build_deps.sh builds it)" >&2
  exit 1
else
  echo "==> Release build (Homebrew toolchain, arm64-only)"
  # a folder of its own: macdeployqt deploys in place, and a qt.conf left
  # in the development build's bundle would send that build's Qt looking
  # for its plugins and translations inside it
  BUILD="$ROOT/build-dmg"
  QT_BIN="$(brew --prefix qt)/bin"
  QT_TRANSLATIONS="$(brew --prefix)/share/qt/translations"
  cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    ${BUNDLE_CMAKE_ARGS[@]+"${BUNDLE_CMAKE_ARGS[@]}"} > /dev/null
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
"$QT_BIN/macdeployqt" "$APP" -always-overwrite "${extra[@]}" \
  ${BUNDLE_DEPLOY_ARGS[@]+"${BUNDLE_DEPLOY_ARGS[@]}"}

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
