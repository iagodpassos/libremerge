#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run the app's headless selftest suite against a given binary.
# Usage: run_selftests.sh <libremerge-binary>
# Fixtures are regenerated before every test (selftest-save mutates them).
set -u
BIN="${1:?usage: run_selftests.sh <libremerge-binary>}"
export QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-offscreen}"

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

make_fixtures() {
  awk 'BEGIN{for(i=1;i<=800;i++) print "line " i " common text here"}' \
    > "$TMP/left.txt"
  awk 'BEGIN{for(i=1;i<=800;i++){
    if(i%100==0) print "line " i " CHANGED on right";
    else if(i==250){print "line 250 common text here"; print "extra right line"}
    else print "line " i " common text here"}}' > "$TMP/right.txt"
  printf 'id,name,price\n1,apple,10\n2,banana,20\n3,cherry,30\n4,date,40\n' \
    > "$TMP/left.csv"
  printf 'id,name,price\n1,apple,11\n2,banana,20\n3,cereja,30\n5,elder,50\n' \
    > "$TMP/right.csv"
  # 3-way: one line, three versions (pane-relative merge flow)
  printf 'alpha\nversion = "A"\ncommon\n' > "$TMP/w3a.txt"
  printf 'alpha\nversion = "B"\ncommon\n' > "$TMP/w3b.txt"
  printf 'alpha\nversion = "C"\ncommon\n' > "$TMP/w3c.txt"
  # 64x48 white PNG vs the same with a red and a green box (2 differences)
  base64 -d > "$TMP/left.png" <<'PNG'
iVBORw0KGgoAAAANSUhEUgAAAEAAAAAwCAYAAAChS3wfAAAAdElEQVR4nO3QQREAAAiAMPuX1hh7yBJwzD43OkBrgA7QGqADtAboAK0BOkBrgA7QGqADtAboAK0BOkBrgA7QGqADtAboAK0BOkBrgA7QGqADtAboAK0BOkBrgA7QGqADtAboAK0BOkBrgA7QGqADtAboAO0AM+HSwnsOK34AAAAASUVORK5CYII=
PNG
  base64 -d > "$TMP/right.png" <<'PNG'
iVBORw0KGgoAAAANSUhEUgAAAEAAAAAwCAYAAAChS3wfAAAAiElEQVR4nO3QQQrDMBAEwX16fm6fc7INMkWibtBNLEPNsXmjB+gC0AN0AegBugD0AF0AeoDuPsDMs/cjBXD/ZwABBBBAAAEEEEAAmwL8aQHoAboA9ABdAHqALgA94Kr5zNdbfn/5xcUFEMDmAG8XgB6gC0AP0AWgB+gC0AN0AegBugD0AN32ACcCDIwDSDcRXgAAAABJRU5ErkJggg==
PNG
  # 40x40 with a blue box past the edge of a 30x30 one: copying it all
  # grows the smaller image (WinIMerge's #42)
  base64 -d > "$TMP/big.png" <<'PNG'
iVBORw0KGgoAAAANSUhEUgAAACgAAAAoCAIAAAADnC86AAAANUlEQVR4nO3NIREAAAgAMZLQPwqxaIDAINjduxeLyjwpwGAwGAwGg8FgMBj8Ep4/GAwGr+EGjRBZW+HdLAIAAAAASUVORK5CYII=
PNG
  base64 -d > "$TMP/small.png" <<'PNG'
iVBORw0KGgoAAAANSUhEUgAAAB4AAAAeCAIAAAC0Ujn1AAAAJ0lEQVR4nGM4ISdHI8QwavSo0aNGjxo9avSo0aNGjxo9avSo0eQjAE1lkj7s7aamAAAAAElFTkSuQmCC
PNG
}

fails=0
run_one() { # $1 = selftest name, $2/$3[/$4] = files
  make_fixtures
  if "$BIN" "--$1" "${@:2}" > "$TMP/output.txt" 2>&1; then
    echo "ok: $1"
  else
    echo "FAIL: $1 (exit $?)"
    # what it printed, Qt's own messages left out
    grep -v '^qt\.' "$TMP/output.txt" | tail -n 40 | sed 's/^/    /'
    fails=$((fails + 1))
  fi
}

for t in selftest-merge selftest-save selftest-undo selftest-undo-scroll \
         selftest-nav selftest-copy; do
  run_one "$t" "$TMP/left.txt" "$TMP/right.txt"
done
run_one selftest-undo-rescan
run_one selftest-undo-ghosts
run_one selftest-last-line
run_one selftest-scroll-sync
run_one selftest-diff-from-cursor
run_one selftest-diff-scroll
run_one selftest-table-options
run_one selftest-image-options
run_one selftest-table-3way
run_one selftest-table-edit
run_one selftest-table-ignore-column
run_one selftest-tree-sitter
run_one selftest-editor-tabs
run_one selftest-auto-indent
run_one selftest-window-placement
run_one selftest-trash-portal
run_one selftest-backup
run_one selftest-patch
run_one selftest-folder-report
run_one selftest-file-report
run_one selftest-options-file
run_one selftest-shell-integration
run_one selftest-sandbox-access
run_one selftest-tip-jar
run_one selftest-eol
run_one selftest-command-line
run_one selftest-subfolders
run_one selftest-folder-enter
run_one selftest-folder-options
run_one selftest-folder-rename-move
run_one selftest-folder-close
run_one selftest-folder-hide-items
run_one selftest-selector-arrows
run_one selftest-project
run_one selftest-system-page
run_one selftest-external-editor
run_one selftest-image-svg
run_one selftest-image-multipage
run_one selftest-codepage
run_one selftest-folder-selection
run_one selftest-hex
run_one selftest-hex-edit
run_one selftest-hex-header
run_one selftest-path-bars
run_one selftest-unique-items
run_one selftest-location-pane
run_one selftest-find-replace
run_one selftest-markers
run_one selftest-open-enter
run_one selftest-archive
run_one selftest-archive-hardlink
run_one selftest-archive-mixed
run_one selftest-archive-up
run_one selftest-folder3
run_one selftest-service
run_one selftest-marker
run_one selftest-folder-sync
run_one selftest-folder-copy-to
run_one selftest-select-font
run_one selftest-folder3-ops
run_one selftest-folder-content
run_one selftest-compare-methods
run_one selftest-show-filters
# native menu check: runs under cocoa (dmg validation), skips offscreen
LIBREMERGE_LANGUAGE=pt_BR run_one selftest-app-menu
LIBREMERGE_LANGUAGE=de run_one selftest-app-menu
LIBREMERGE_LANGUAGE=es run_one selftest-app-menu
LIBREMERGE_LANGUAGE=ca run_one selftest-app-menu
LIBREMERGE_LANGUAGE=fr run_one selftest-app-menu
LIBREMERGE_LANGUAGE=zh_CN run_one selftest-app-menu
run_one selftest-about
run_one selftest-window-icon
run_one selftest-options
run_one selftest-general-options
run_one selftest-tab-close
run_one selftest-line-diffs
run_one selftest-copy-granularity
run_one selftest-pane-menu
run_one selftest-table-menu
run_one selftest-ignored-diffs
run_one selftest-syntax-menu
run_one selftest-syntax-options
run_one selftest-color-schemes
run_one selftest-color-pages
run_one selftest-archive-options
run_one selftest-view-eol
run_one selftest-wrap-lines
run_one selftest-copy-advance-buttons
run_one selftest-identical
run_one selftest-reload
run_one selftest-compare-options
run_one selftest-filters
run_one selftest-file-filters
run_one selftest-filter-menu
run_one selftest-display-filter
run_one selftest-line-filter
run_one selftest-theme
run_one selftest-menu-roles
LIBREMERGE_LANGUAGE=en run_one selftest-qt-i18n
LIBREMERGE_LANGUAGE=pt_BR run_one selftest-qt-i18n
LIBREMERGE_LANGUAGE=de run_one selftest-qt-i18n
LIBREMERGE_LANGUAGE=es run_one selftest-qt-i18n
LIBREMERGE_LANGUAGE=ca run_one selftest-qt-i18n
LIBREMERGE_LANGUAGE=fr run_one selftest-qt-i18n
LIBREMERGE_LANGUAGE=zh_CN run_one selftest-qt-i18n
# the accelerator letters of the menus, one item each, in every catalog
# (English keeps WinMerge's letters as they stand)
for lang in pt_BR de es ca fr zh_CN; do
  LIBREMERGE_LANGUAGE=$lang run_one selftest-menu-mnemonics
done
# (the request for a star and the Help menu's pages, in every language)
for lang in en pt_BR de es ca fr zh_CN; do
  LIBREMERGE_LANGUAGE=$lang run_one selftest-star-prompt
done
run_one selftest-desktop-integration
run_one selftest-table "$TMP/left.csv" "$TMP/right.csv"
run_one selftest-image "$TMP/left.png" "$TMP/right.png"
run_one selftest-image "$TMP/big.png" "$TMP/small.png"
run_one selftest-merge3 "$TMP/w3a.txt" "$TMP/w3b.txt" "$TMP/w3c.txt"
run_one selftest-auto-merge
run_one selftest-ghost-hatch

echo "== $fails failure(s)"
exit "$((fails > 0 ? 1 : 0))"
