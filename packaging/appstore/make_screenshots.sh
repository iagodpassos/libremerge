#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The Mac App Store's screenshots, in English and in Portuguese, from the
# synthetic samples beside this script:
#   packaging/appstore/make_screenshots.sh [LibreMerge.app] [output folder]
# The app is a build that runs outside the App Sandbox (build/app's, by
# default): the sandboxed one would ask for each sample folder. Each picture
# is the window at 1280x800 points, 2560x1600 pixels on a Retina display
# (1280x800 elsewhere, which the store takes too). LibreMerge opens in the
# background (open -g) on a settings file of its own: the user's settings
# and focus are left alone. In review/, the tips' picture App Store Connect
# asks of each in-app purchase: their window over a comparison, with the US
# storefront's prices.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
app=${1:-$root/build/app/LibreMerge.app}
out=${2:-$root/build/appstore-screenshots}
[ -d "$app" ] || { echo "no app at $app" >&2; exit 1; }

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -R "$here/samples/." "$work/"

# the folder comparison's dates: the old version's files from November,
# the new one's from December, save the files and folders it left alone
old=$work/folders/web-app-1.4
new=$work/folders/web-app-1.5
find "$old" -exec touch -t 202611201030 {} +
find "$new" -exec touch -t 202612101645 {} +
while IFS= read -r -d '' path; do
	rel=${path#"$new"/}
	if [ -f "$path" ] && [ -f "$old/$rel" ] && cmp -s "$path" "$old/$rel"; then
		touch -t 202611201030 "$path"
	elif [ -d "$path" ] && [ -d "$old/$rel" ] && diff -rq "$old/$rel" "$path" >/dev/null; then
		touch -t 202611201030 "$path"
	fi
done < <(find "$new" -mindepth 1 -depth -print0)

# the first difference selected, and the theme (Qt's [General] is %General)
printf '[%%General]\nScrollToFirstDiff=true\n\n[Appearance]\nTheme=light\n' > "$work/light.ini"
printf '[%%General]\nScrollToFirstDiff=true\n\n[Appearance]\nTheme=dark\n' > "$work/dark.ini"

# shot <language> <folder> <name> <light|dark> <LibreMerge's arguments...>
shot() {
	local language=$1 folder=$2 name=$3 theme=$4
	shift 4
	mkdir -p "$out/$folder"
	cp "$work/$theme.ini" "$work/run.ini"
	rm -f "$out/$folder/$name.png"
	open -g -n -W \
		--env LIBREMERGE_SCREENSHOT="$out/$folder/$name.png" \
		--env LIBREMERGE_SCREENSHOT_SIZE=1280x800 \
		--env LIBREMERGE_LANGUAGE="$language" \
		--env LIBREMERGE_SCREENSHOT_TIPS="$tips" \
		-a "$app" --args -inifile "$work/run.ini" "$@"
	if [ -s "$out/$folder/$name.png" ]; then
		sips -g pixelWidth -g pixelHeight "$out/$folder/$name.png" |
			awk -v n="$folder/$name" '/pixelWidth/ { w = $2 } /pixelHeight/ { h = $2 } END { print n ": " w "x" h }'
	else
		echo "$folder/$name: no picture" >&2
		return 1
	fi
}

s=$work
tips=
for pair in en:en-US pt_BR:pt-BR; do
	language=${pair%%:*}
	folder=${pair#*:}
	shot "$language" "$folder" 1-file light -dl inventory_v1.py -dr inventory_v2.py \
		"$s/py/inventory_v1.py" "$s/py/inventory_v2.py"
	shot "$language" "$folder" 2-merge light -dl mine.yaml -dm base.yaml -dr theirs.yaml \
		"$s/merge/mine.yaml" "$s/merge/base.yaml" "$s/merge/theirs.yaml"
	shot "$language" "$folder" 3-folder light -r "$old" "$new"
	shot "$language" "$folder" 4-image light -t image -dl chart_v1.svg -dr chart_v2.svg \
		"$s/img/chart_v1.svg" "$s/img/chart_v2.svg"
	shot "$language" "$folder" 5-dark dark -dl shapes_v1.cpp -dr shapes_v2.cpp \
		"$s/cpp/shapes_v1.cpp" "$s/cpp/shapes_v2.cpp"
	shot "$language" "$folder" 6-table light -dl sales_q3.csv -dr sales_q3_revised.csv \
		"$s/csv/sales_q3.csv" "$s/csv/sales_q3_revised.csv"
done
tips='$1.99,$4.99,$9.99,$19.99'
shot en review tips light -dl inventory_v1.py -dr inventory_v2.py \
	"$s/py/inventory_v1.py" "$s/py/inventory_v2.py"
echo "==> $out"
