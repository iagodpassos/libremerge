<p align="center">
  <img src="packaging/linux/icons/libremerge-256.png" width="128" alt="LibreMerge's icon">
</p>

<h1 align="center">LibreMerge</h1>

<p align="center">
  <b>WinMerge, beyond Windows.</b><br>
  A free and open source tool for macOS and Linux that compares and merges
  files, folders, images and tables, with WinMerge's own comparison engine
  and the layout its users already know.
</p>

<p align="center">
  <a href="https://github.com/iagodpassos/libremerge/actions/workflows/ci.yml"><img
    alt="CI" src="https://github.com/iagodpassos/libremerge/actions/workflows/ci.yml/badge.svg"></a>
  <a href="https://github.com/iagodpassos/libremerge/releases/latest"><img
    alt="Latest release" src="https://img.shields.io/github/v/release/iagodpassos/libremerge"></a>
  <img alt="macOS 14.4 or later, Linux, FreeBSD and OpenBSD"
    src="https://img.shields.io/badge/platform-macOS%2014.4%2B%20%7C%20Linux%20%7C%20BSD-lightgrey">
  <a href="LICENSE"><img alt="License: GPL v3 or later"
    src="https://img.shields.io/badge/license-GPL--3.0--or--later-blue"></a>
  <a href="https://github.com/iagodpassos/libremerge/stargazers"><img alt="GitHub stars"
    src="https://img.shields.io/github/stars/iagodpassos/libremerge?style=flat"></a>
</p>

<p align="center">
  <a href="https://github.com/iagodpassos/libremerge/releases/latest"><img
    alt="Download for macOS"
    src="https://img.shields.io/badge/Download-macOS-1f1f22?style=for-the-badge&logo=apple&logoColor=white"></a>
  <a href="#linux"><img alt="Get it for Linux"
    src="https://img.shields.io/badge/Get%20it-Linux-1f1f22?style=for-the-badge&logo=linux&logoColor=white"></a>
  <a href="#macos"><img alt="Install with Homebrew"
    src="https://img.shields.io/badge/brew%20install-libremerge-1f1f22?style=for-the-badge&logo=homebrew&logoColor=white"></a>
  <a href="https://buymeacoffee.com/iagodpassos"><img alt="Buy me a coffee"
    src="https://img.shields.io/badge/Buy%20me%20a%20coffee-ffdd00?style=for-the-badge&logo=buymeacoffee&logoColor=black"></a>
</p>

<p align="center">
  <sub>LibreMerge is free and made by one person. If it saves you time,
  <a href="https://buymeacoffee.com/iagodpassos">a coffee</a> or a
  <a href="https://github.com/iagodpassos/libremerge/stargazers">star</a>
  keeps it going (<a href="#support">crypto</a> works too).</sub>
</p>

![A file comparison in LibreMerge, over a folder comparison](docs/images/readme-hero.png)

## What it does

LibreMerge reuses the battle-tested comparison engine of
[WinMerge](https://winmerge.org/) and rebuilds its interface with Qt 6,
since the original is written in MFC and cannot leave Windows. If you know
WinMerge, you already know LibreMerge: the layout, the colors, the menus and
the shortcuts are meant to be the same.

- **Files, two or three at a time**: side by side, every change highlighted
  down to the character, copied from one side to the other with a click.
  Type in the panes and the comparison follows.
- **Folders and archives**: a tree or a flat list, scanned in the
  background, with WinMerge's seven compare methods, its filters, and copy
  and delete between the sides. Zip, 7z and tar archives open as folders.
- **Images, tables and binaries**: WinMerge's image engine (overlays, blink,
  the pages of GIF, TIFF, SVG and PDF), CSV and TSV files compared cell by
  cell as grids, and a hex view with the editor WinMerge embeds.
- **Three-way merges for git**: conflicts open with the merged result in the
  middle pane, as `git mergetool` and `git difftool`.
- **WinMerge's engine, not a lookalike**: GNU diffutils and git's xdiff
  (Myers, minimal, patience and histogram), moved blocks, line and
  substitution filters, and differences in whitespace, case, blank lines,
  line endings or comments left out on request.
- **Syntax highlighting** for 48 languages with WinMerge's own parsers, and
  23 more through Tree-sitter; WinMerge's color schemes, for light and dark.
- **Patches**: diff's normal, context or unified output, or WinMerge's HTML,
  from the open comparisons or the files picked in a folder comparison.
- **Reports** as WinMerge writes them: of a folder comparison, a comma- or
  tab-separated list, HTML in the list's colors and icons (with a page for
  each file that differs, if asked) or its XML; of the open file
  comparisons, one HTML page with their texts, tables and images side by
  side.
- **At home with WinMerge's files**: its command line, its `.WinMerge`
  projects, its options exported and imported in its format, and a Finder,
  Dolphin, Nemo or Nautilus menu like its shell extension.

The interface follows the system language and supports English, Spanish,
Catalan, French, German, Brazilian Portuguese and Simplified Chinese.
The full list, menu by menu, is in
[docs/features.md](docs/features.md).

## Screenshots

<table>
  <tr>
    <td width="50%"><img src="docs/images/readme-merge.png"
      alt="A three-way merge of YAML files"><br>
      <sub>A three-way merge: what each side changed from the base, and the
      conflicts between them.</sub></td>
    <td width="50%"><img src="docs/images/readme-folder.png"
      alt="A folder comparison as a tree"><br>
      <sub>Two versions of a project, folder by folder, with sizes and
      dates.</sub></td>
  </tr>
  <tr>
    <td><img src="docs/images/readme-image.png"
      alt="Two versions of a chart compared as images"><br>
      <sub>Images compared by their pixels, SVG and PDF included.</sub></td>
    <td><img src="docs/images/readme-table.png"
      alt="Two CSV files compared as tables"><br>
      <sub>CSV and TSV files as tables, cell by cell.</sub></td>
  </tr>
  <tr>
    <td><img src="docs/images/readme-dark.png"
      alt="A C++ comparison in the dark theme"><br>
      <sub>The dark theme, following the system or picked in the
      Options.</sub></td>
    <td><img src="docs/screenshots/linux-debian.png"
      alt="LibreMerge on Debian, with GNOME"><br>
      <sub>The same LibreMerge on Linux (Debian, with GNOME).</sub></td>
  </tr>
</table>

## Install

### macOS

macOS 14.4 (Sonoma) or later, on Apple silicon or Intel. macOS 12 and 13
stay with [LibreMerge 0.9.9](https://github.com/iagodpassos/libremerge/releases/tag/v0.9.9),
the last release that runs on them.

- **Homebrew**: `brew install --cask iagodpassos/tap/libremerge`. Recent
  Homebrew asks you to trust third-party taps first:
  `brew trust iagodpassos/tap`.
- **Download** the disk image for your Mac from the
  [latest release](https://github.com/iagodpassos/libremerge/releases/latest).
  Choose `LibreMerge-<version>-arm64.dmg` for Apple silicon or
  `LibreMerge-<version>-x86_64.dmg` for Intel. The universal
  `LibreMerge-<version>.dmg`, when offered, works on both.
  Open the image and drag LibreMerge to Applications. The release builds
  are signed with a Developer ID and notarized by Apple.

LibreMerge adds itself to the Finder's context menu, as WinMerge does to
Explorer's, and *Options > Shell Integration* picks the simple menu or the
advanced one (*Select Left*, *Compare*, *Compare As*...). It turns the menu
on the first time it runs from Applications; the page's *Unregister* button,
or *System Settings > General > Login Items & Extensions*, turns it off.

### Linux

- **AppImage**, for any distribution on x86_64 or arm64 with glibc 2.35 or
  later (Debian 12, Ubuntu 22.04, Mint 21, Fedora 36, Arch and newer):
  download the one for your architecture from the
  [latest release](https://github.com/iagodpassos/libremerge/releases/latest),
  then `chmod +x LibreMerge-*.AppImage` and run it. Qt, ICU and POCO come
  inside. Run it once with `--install-desktop-integration` to add it to the
  applications menu and the file managers' context menu
  (`--remove-desktop-integration` takes them out again).
- **Homebrew on Linux**: `brew install --cask iagodpassos/tap/libremerge`
  installs the AppImage into `~/Applications`, with the menus and a
  `libremerge` command on your PATH.
- **Arch Linux**: `packaging/aur/PKGBUILD` builds and installs the latest
  release with `makepkg -si`, and `packaging/aur-git/PKGBUILD` the `main`
  branch, as `libremerge-git`.
- **Flatpak**: [`packaging/flatpak`](packaging/flatpak) has a manifest on
  the KDE runtime, and its README says how to build it. LibreMerge is not on
  Flathub yet.

The context menu of Dolphin, Nemo and Nautilus follows *Options > Shell
Integration*, as on the Mac. Nautilus needs its Python extensions
(`python3-nautilus` on Debian and Ubuntu, `nautilus-python` on Fedora,
`python-nautilus` on Arch). Native `.deb` packages come back if there is
demand: open an issue if you need them.

### FreeBSD and OpenBSD

Ports with binary packages and build instructions are maintained
downstream, in step with each release, at
[libremerge-bsd](https://github.com/AlfredoLlaquet/libremerge-bsd).

### From source

A C++17 compiler, CMake 3.24 or later, Ninja, Qt 6.4 or newer, POCO, ICU,
Boost (headers), libarchive, re2c and lemon. On macOS:
`brew install cmake ninja qt poco icu4c boost googletest re2c lemon libarchive`;
on Debian and Ubuntu, the packages are listed in
[`.github/workflows`](.github/workflows).

```sh
cmake -S . -B build -G Ninja  # -DLM_BUILD_TESTS=OFF leaves the tests out
cmake --build build
ctest --test-dir build        # the engine's test suite
./build/app/libremerge        # on macOS: open build/app/LibreMerge.app
```

The first configure downloads the sources of the Tree-sitter grammars
WinMerge uses, about 12 MB (`-DLM_TREE_SITTER_GRAMMARS=OFF` builds without
them).

On macOS, run `packaging/build_deps.sh` to prepare the universal toolchain.
Then `packaging/make_dmg.sh` builds once and packages separate Apple silicon
and Intel images. Use `--universal` for a single image that runs on both, or
`--native` for just the current architecture with the Homebrew toolchain.

## Use with git

Conflicts open in the familiar three panes, with the merged result in the
middle one.

```sh
git config --global merge.tool libremerge
git config --global mergetool.libremerge.cmd \
  '/Applications/LibreMerge.app/Contents/MacOS/LibreMerge "$LOCAL" "$MERGED" "$REMOTE"'

git config --global diff.tool libremerge
git config --global difftool.libremerge.cmd \
  '/Applications/LibreMerge.app/Contents/MacOS/LibreMerge "$LOCAL" "$REMOTE"'
```

On Linux, the same with `libremerge` (or the AppImage's path) in place of
the bundle's. Then run `git mergetool` after a conflict, resolve it in the
middle pane, save and close the window.

WinMerge's switches work here too: `-e -u -wl -wr -fm -dl Local -dm Merged
-dr Remote` in front of the paths makes Esc close the window, keeps the
files out of the recent comparisons, opens the outer panes read-only with
the focus on the middle one, and names the three panes. LibreMerge saves a
`.bak` copy next to the file, as WinMerge does (*Options > Backup Files*
turns it off), and `git mergetool` keeps a `.orig` file unless
`mergetool.keepBackup` is `false`.

## Command line

LibreMerge reads WinMerge's command line, with `-` in front of each switch
(`/` starts a path on macOS and Linux); `libremerge --help` lists them.

```sh
libremerge left.txt right.txt                  # two files
libremerge base.txt mine.txt theirs.txt        # three
libremerge -r old/ new/                        # two folders, with their subfolders
libremerge -e -u -wl -dl "Base" -dr "Mine" base.txt mine.txt
libremerge -noninteractive -enableexitcode -noprefs old/ new/ && echo same
```

<details>
<summary><b>The switches that work today</b></summary>

The descriptions (`-dl`, `-dm`, `-dr`), read-only sides (`-wl`, `-wm`,
`-wr`), the focus (`-fl`, `-fm`, `-fr`), `-e`, `-x` and `-xq`, `-u`, the
auto-merge of three files (`-al`, `-am`, `-ar`), the window type (`-t`), the
compare method (`-m`), the subfolders (`-r`, `-r-`),
the file filter (`-f`), the display filter (`-displayfilter`, `-fd`), the
line and character to go to (`-l`, `-c`),
`-fileext`, the codepage (`-cp`), the table switches, the compare options
(`-ignorews` and the like, and any option of the Options by WinMerge's name
with `-cfg`), the output file (`-o`), the comparison's report (`-or`: of
a folder comparison, in the style last picked in Tools > Generate Report; of
a file comparison, its HTML page), `-noprefs`,
`-inifile`, `-self-compare`, `-new`, `-minimize`, `-maximize`,
`-show-dialog`, `-show-compare-as-menu` (the window the paths compare in,
picked from a menu) and `-set-usertasks-to-jumplist` (the tasks of
*Options > Shell Integration*).

For scripts, `-noninteractive` answers every message box with Cancel (its
text goes to the terminal) and closes once the comparison is done, without
a window where Qt's offscreen platform is there, and `-enableexitcode` makes
the exit code 0 for identical files or folders, 1 for different ones and 2
on an error.

`-al`, `-am` and `-ar` merge into their pane what only one of the other two
changed, as *Merge > Auto Merge* does, and leave the conflicts for you;
with `-noninteractive -o merged.txt` the merged pane is written there.

Not yet: plugins (`-unpacker`, `-prediffer`, `-aligner`) and
`-clipboard-compare`; LibreMerge says so on the terminal when it meets them. Windows' own
switches for a single instance (`-s`, `-sw`, `-g`) are taken and have no
effect: each run is a separate LibreMerge, which a caller waits for anyway.
</details>

## FAQ

<details>
<summary><b>Is it free?</b></summary>

Yes, and open source, under the GNU GPL v3 or later: every feature, for
everyone, with no account. If it saves you time, you can
[support it](#support).
</details>

<details>
<summary><b>Does it send anything anywhere?</b></summary>

No. LibreMerge makes no network connections of its own: no telemetry, no
analytics, no crash reporter and no update checks. Your files and settings
stay on your computer. See the [privacy policy](PRIVACY.md).
</details>

<details>
<summary><b>How close is it to WinMerge?</b></summary>

The comparisons come from WinMerge's own engine, checked against its test
suite, and the windows, menus, options and shortcuts follow WinMerge's.
*Merge > Auto Merge* works as WinMerge's does with its merge result pane
turned off: the pane you are in takes the changes. Missing for now: plugins
and the merge result pane.
</details>

<details>
<summary><b>Can I bring my WinMerge settings and projects?</b></summary>

Yes. *File > Open Project* opens WinMerge's `.WinMerge` project files, and
*Options > Export* and *Import* read and write the options in WinMerge's
format, so the ones both have carry over.
</details>

<details>
<summary><b>Do PDF files compare on Linux?</b></summary>

With the distribution's Qt PDF image plugin installed:
`qt6-image-formats-plugin-pdf` on Debian, Ubuntu and their derivatives,
`qt6-webengine` on Arch. The AppImage cannot load Fedora's or openSUSE's,
which those distributions tie to their own Qt, nor the plugin of a Qt newer
than its own; built from source against the distribution's Qt, LibreMerge
takes its plugin there too.
</details>

<details>
<summary><b>Copy to Left and Advance does nothing on GNOME</b></summary>

GNOME keeps Ctrl+Alt+Left and Ctrl+Alt+Right for switching workspaces, so
they never reach LibreMerge; the toolbar buttons and the Merge menu still
work. These commands leave the workspace switch on GNOME's other keys
(Super+Page Up/Down and Super+Alt+Left/Right):

```sh
gsettings set org.gnome.desktop.wm.keybindings switch-to-workspace-left "['<Super>Page_Up', '<Super><Alt>Left']"
gsettings set org.gnome.desktop.wm.keybindings switch-to-workspace-right "['<Super>Page_Down', '<Super><Alt>Right']"
```
</details>

<details>
<summary><b>Windows?</b></summary>

On Windows, use [WinMerge](https://winmerge.org/) itself.
</details>

## Support

If LibreMerge saves you time, you can
[buy me a coffee](https://buymeacoffee.com/iagodpassos), or give the
repository a star.

<details>
<summary><b>Donate in crypto</b></summary>

**Bitcoin (BTC)**
```
bc1q6zqluhqta4lud8vmzepdfxyp87ags3yf6htfau
```

**Solana (SOL)**
```
FR2ncB2yHZQ1pB6KmwjWu7hsuM2hNY2xqCQC8GQjUAuP
```

**Ethereum (ETH)**
```
0xF82f53D4D38471b44A00D1e55e61325A1b268D48
```

**Monero (XMR)**
```
47JW4qR9z8RCSLBLqYiRN6hDg4QwZs1ad9XdzsziVWXD4fKyeUhCw6xdSQZ9Tp41dPbcfGGoCNuH2FaUyPGVsVJNQVBHDAb
```
</details>

## AI-assisted development

This port was built with the assistance of **Claude Fable 5**, an AI model
by [Anthropic](https://www.anthropic.com): the engine's portability layer,
the Qt interface and the release tooling came out of AI-assisted
pair-programming sessions. Everything that ships is validated against
WinMerge's own engine test suite and an application selftest suite, on
macOS and Linux CI.

## Relationship to WinMerge, license

LibreMerge is an independent port based on the comparison engine of
[WinMerge](https://winmerge.org/), © Dean P. Grimm / Thingamahoochie
Software and the WinMerge contributors, licensed GPL-2.0-or-later. Vendored
engine sources keep their original headers; the port layer and the Qt
application are new code. [docs/VENDORED.md](docs/VENDORED.md) has the
exact provenance and the policy for local changes.

LibreMerge as a whole is distributed under the **GNU GPL v3.0 or later**
([LICENSE](LICENSE)).

**LibreMerge is not affiliated with or endorsed by the WinMerge project.**
The name and the icon are original to this project.

## Roadmap and contributing

Next: Linux packages (the AUR first),
and, if it proves itself, offering the portable engine fixes back to
WinMerge ([WinMerge/winmerge#141](https://github.com/WinMerge/winmerge/issues/141)
tracks the idea of a cross-platform interface).

Issues and pull requests are welcome. Everyone who helps is credited in
[CONTRIBUTORS.md](CONTRIBUTORS.md), which the About box shows too.
