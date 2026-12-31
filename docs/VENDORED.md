# Vendored code provenance

LibreMerge vendors the comparison engine of **WinMerge**.

- **Origin repository:** https://github.com/WinMerge/winmerge
- **Commit:** `025783931ee4e6c01d3791108f4557cec4073048` (master, 2026-12-21)
- **License of vendored code:** GPL-2.0-or-later (original SPDX headers preserved in every file). `Externals/xdiff` is LGPL-2.1 (from git's LibXDiff fork). `Src/diffutils` is GPLv2+ (© Free Software Foundation).
- **LibreMerge as a whole:** GPL-3.0-or-later (a valid downstream license of GPL-2.0-or-later + compatible with Qt 6 / LGPLv3).

## Vendored paths (upstream layout preserved)

| Local path | Upstream path | Role |
|---|---|---|
| `engine/Src/diffutils/` | `Src/diffutils/` | GNU diff fork — line-based file diff engine |
| `engine/Externals/xdiff/` | `Externals/xdiff/` | git's xdiff (histogram/patience algorithms) |
| `engine/Src/CompareEngines/` | `Src/CompareEngines/` | Folder-compare methods (byte, binary, time/size, existence, quick) |
| `engine/Src/FilterEngine/` | `Src/FilterEngine/` | Filter expression language (re2c lexer, lemon parser) |
| `engine/Src/*.{cpp,h}` | `Src/*.{cpp,h}` | Diff orchestration: `DiffWrapper`, `DiffList`, `DirScan`, `DiffContext`, `FolderCmp`, `DirTravel`, moved-block detection, `stringdiffs`, file/line/substitution filters, `codepage_detect`, `TableProps` (the table layout `DiffWrapper` takes), `TreeSitterParser` (Tree-sitter highlighting and comment detection), `OptionsEditorSyntax` (the extensions of each file type, Options > Editor > Syntax, where the SQL dialect moves the `sql` extension between the SQL, PostgreSQL and MySQL types as `PropEditorSyntax::MoveSqlExtension` does), `OptionsProject` (what a project file brings in and keeps, Options > Project), `OptionsDiffColors`, `OptionsDirColors`, `OptionsSyntaxColors` and `OptionsCustomColors` (the color options a color scheme fills) |
| `engine/Src/Common/` | `Src/Common/` | Portable utilities: `unicoder`, `UnicodeString`, `UniFile`, `paths`, `OptionsMgr`/`IniOptionsMgr`, `charsets`, `TempFile` support |
| `tests/` | `Testing/GoogleTest/` | Upstream unit tests for the engine + `TestData/` |
| `engine/Externals/crystaledit/editlib/` | `Externals/crystaledit/editlib/` | The editor's language definitions (`TextDefinition`), its built-in parsers and `SyntaxColors` (the editor's colors and their defaults) |
| `tests/SyntaxParsers/CobolParser_test.cpp` | `Externals/crystaledit/test/cobolTests.cpp` | The COBOL parser's test, moved from Visual Studio's framework to GoogleTest |
| `tests/SyntaxParsers/SqlParser_test.cpp` | `Externals/crystaledit/test/SqlTests.cpp` | The SQL parser's test (its T-SQL, PostgreSQL and MySQL dialects), moved the same way |
| `ColorSchemes/` | `ColorSchemes/` | WinMerge's seven color schemes (Options > Colors > Color Schemes), byte for byte; `VS Dark.ini` is rkodey's [winmerge-visual-studio-dark](https://github.com/rkodey/winmerge-visual-studio-dark), as WinMerge ships it |
| `engine/Externals/tree-sitter/` | `Externals/tree-sitter/` | [Tree-sitter](https://github.com/tree-sitter/tree-sitter)'s runtime, 0.25.10, as WinMerge vendors it (`lib.c` builds it) — MIT, its Unicode headers under ICU's license |
| `engine/Externals/winimerge/src/WinIMergeLib/` | [WinMerge/winimerge](https://github.com/WinMerge/winimerge) `src/WinIMergeLib/` @ `10e78f722` (the commit WinMerge pins) | Image-compare core: `ImgDiffBuffer.hpp` (block diff, overlay, blink, wipe), `ImgMergeBuffer.hpp` (copy diff, undo, save), `Diff.hpp` (embedded xdiff for insertion/deletion alignment) — GPL-2.0-or-later |

The WinIMerge image wrapper (`image.hpp`, FreeImagePlus-based) and
`ImgConverter.hpp` (WIC/Direct2D/GDI+, Windows-only) are **not** vendored;
`engine/ports/imgmerge/` reimplements the same API over `QImage` (FreeImage
is unmaintained as a system package — Homebrew deprecates it in 2027 over
open CVEs). The vendored algorithm headers therefore run on identical BGRA
scanlines and produce the same diffs; format support follows Qt's decoders
instead of FreeImage's. What FreeImage writes and Qt does not, GIF and
multi-page TIFF, `engine/ports/imgmerge/ImageWriters.hpp` writes: an
animated GIF with its frames' delays and its looping (a color table per
frame, a median cut when a frame has more than 256 colors), a TIFF page
by page (8-bit RGB or RGBA, Deflate). As FreeImage does with a frame
edited, the pages keep their delays; unlike it, a TIFF of another depth
(1-bit, 16-bit) is written back in 8 bits per channel.

`ImgConverter.hpp`, which upstream's 64-bit build draws PDF and SVG files
with (Windows.Data.Pdf, Direct2D) and its EMF/WMF through GDI+, is written
again over Qt's image plugins for PDF and SVG: as upstream, the plain
decoder leaves those files to it, a PDF's pages are the image's pages and
both are drawn at Image > Vector Image Scaling. Windows metafiles have no
reader here.

## Tree-sitter grammars

WinMerge colors files through Tree-sitter too, in the order its highlight
mode sets (Options > Editor; by default "Built-in first", Tree-sitter for
the languages its built-in parsers lack), with grammars built apart, in
[WinMerge/tree-sitter-grammars](https://github.com/WinMerge/tree-sitter-grammars)
(pinned at `f3b6918a`, release 0.2.1). LibreMerge builds the same
grammars from the same commits, downloaded at configure time with their
SHA-256 checked (`engine/TreeSitterGrammars.cmake`), as modules that the
engine's `TreeSitterRegistry` loads from a `TreeSitterGrammars` folder,
and bundles their queries as that repository's `build-grammars.ps1` does:
the bundled `.scm` files match the ones of WinMerge's release 0.2.1 byte
for byte, line endings aside.

| Grammar repository | Version | Grammars built | License |
|---|---|---|---|
| ionide/tree-sitter-fsharp | 0.3.12 | `fsharp`, `fsharp_signature` | MIT |
| justinmk/tree-sitter-ini | v1.4.0 | `ini` | Apache-2.0 |
| tree-sitter-grammars/tree-sitter-markdown | v0.5.3 | `markdown`, `markdown_inline` | MIT |
| tree-sitter-grammars/tree-sitter-properties | v0.3.0 | `properties` | MIT |
| tree-sitter-grammars/tree-sitter-toml | v0.7.0 | `toml` | MIT |
| tree-sitter-grammars/tree-sitter-xml | v0.7.0 | `xml`, `dtd` | MIT |
| tree-sitter-grammars/tree-sitter-yaml | v0.7.2 | `yaml` | MIT |
| tree-sitter/tree-sitter-bash | v0.25.1 | `bash` | MIT |
| tree-sitter/tree-sitter-cpp | v0.23.4 | `cpp` | MIT |
| tree-sitter/tree-sitter-c-sharp | v0.23.5 | `c-sharp` | MIT |
| tree-sitter/tree-sitter-css | v0.25.0 | `css` | MIT |
| tree-sitter/tree-sitter-c | v0.24.2 | `c` | MIT |
| tree-sitter/tree-sitter-go | v0.25.0 | `go` | MIT |
| tree-sitter/tree-sitter-html | v0.23.2 | `html` | MIT |
| tree-sitter/tree-sitter-javascript | v0.25.0 | `javascript` | MIT |
| tree-sitter/tree-sitter-java | v0.23.5 | `java` | MIT |
| tree-sitter/tree-sitter-json | v0.24.8 | `json` | MIT |
| tree-sitter/tree-sitter-php | v0.25.0 | `php`, `php_only` | MIT |
| tree-sitter/tree-sitter-python | v0.25.0 | `python` | MIT |
| tree-sitter/tree-sitter-ruby | v0.23.1 | `ruby` | MIT |
| tree-sitter/tree-sitter-rust | v0.24.2 | `rust` | MIT |
| tree-sitter/tree-sitter-typescript | v0.23.2 | `typescript`, `tsx` | MIT |

The license of each repository, and the runtime's, travel in
`TreeSitterGrammars/licenses`. tree-sitter-typescript's `flow` grammar
stays out: WinMerge builds it from the `tsx` sources, so its module holds
`tree_sitter_tsx` and never loads. Like `build-grammars.ps1`, the build
puts WinMerge's own queries for C and C++ in place of the bundled ones:
`c-highlights.scm` and `cpp-highlights.scm` of that repository's
`custom_queries`, written by WinMerge's maintainer (the repository states
no license), kept in `engine/Externals/tree-sitter-grammars/custom_queries`.

## Translations

LibreMerge mirrors WinMerge's interface, so its translations take
WinMerge's wording wherever WinMerge has the text. They come from the
catalogs of the same commit, `Translations/WinMerge/*.po` and, for the
file manager's menu, `Translations/ShellExtension/*.po`, GPL like the
rest:

| Local file | Upstream catalog | Upstream maintainer and translators |
|---|---|---|
| `app/i18n/libremerge_ca.ts` | `Catalan.po` | Jordi Vilar, Pere Orga |
| `app/i18n/libremerge_de.ts` | `German.po` | Tim Gerundt; René Nicolaus, Winfried Peter, Jörg Schneider |
| `app/i18n/libremerge_es.ts` | `Spanish.po` | Dean Grimm, Jesús M. Delgado 'MacK', Mario Angel, Nelson Ariza, P0rsche-911 |
| `app/i18n/libremerge_fr.ts` | `French.po` | Lolo S.; Gil Andre, Laurent Ganier, Dominique Saussereau, Jean-F Jolin, Need74, t3chnob0y |
| `app/i18n/libremerge_pt_BR.ts` | `Brazilian.po` | as listed in the catalog's header |
| `app/i18n/libremerge_zh_CN.ts` | `ChineseSimplified.po` | Liaobin, xmpdhml, MaysWind, CharlesMengCA, YFdyh000, Yin Gang, zuoyuanchun |

In the files built from WinMerge's catalogs (German, Spanish, Catalan,
French, Simplified Chinese)
every text that is not WinMerge's as it stands carries a translator
comment, which Qt Linguist shows next to it:

- `After WinMerge's "…".` marks WinMerge's translation of that text,
  fitted to a LibreMerge label that differs from it in the accelerator,
  the ending or the shortcut, naming LibreMerge where WinMerge's
  translators named their application, or leaving out Windows and its
  Explorer where they named them; a few accelerators moved to a
  letter that is free in the LibreMerge menu or dialog the label sits
  in;
- `LibreMerge's own text: not in WinMerge's catalog.` marks a text
  translated for LibreMerge, in WinMerge's vocabulary. These are the
  ones a native speaker's review matters most for;
- `WinMerge's catalog leaves this text in English: translated for
  LibreMerge.` marks a text WinMerge has but its translators have not
  reached. The Catalan catalog has many of them; since the sync of
  December 2026 such a text stays in English, as WinMerge shows it,
  and its note reads `WinMerge's catalog leaves this text in English,
  and so does LibreMerge.`;
- `Changed in a native speaker's review; WinMerge's is "…".` marks a
  text of WinMerge's that a native speaker's review replaced, and an own
  text a review reworded says so in its note.

| Catalog | WinMerge's, unchanged | Fitted | LibreMerge's own | Left in English upstream | Changed in review |
|---|---|---|---|---|---|
| German | 951 | 243 | 271 | 0 | 4 |
| Spanish | 932 | 257 | 271 | 9 | 0 |
| Catalan | 583 | 251 | 271 | 364 | 0 |
| French | 950 | 255 | 264 | 0 | 0 |
| Simplified Chinese | 942 | 201 | 264 | 0 | 62 |

The texts WinMerge's translators wrote stay as they are, the odd ones
included: a text follows WinMerge's wording until a review says
otherwise. The German catalog was reviewed by @KrokusPokus in issue #8:
the Defaults button of the Options takes "Voreinstellungen", KDE's word
and Qt's own for the button that restores defaults; the hint of the
path fields on the selection screen became shorter in every language;
and File > Recent Files or Folders reads "Kürzlich verwendet" (in the
menu of the path bar over the panes too), where WinMerge's "Kürzliche
Dateien oder Ordner" reads oddly, the Shift+Delete hint of the path
fields likewise "kürzlich verwendeten Pfad". In the binary comparison's
own dialogs, the values at the caret read "Anzeige der Werte an der
Cursorposition:" and the font size "Schriftgröße in Punkten:".

The Simplified Chinese catalog came with a native speaker's review by
@hinextxx in pull request #32, which rewords 62 of WinMerge's texts:
Redo reads 重做, where WinMerge's 重复 means "repeat"; a project is a
项目 rather than a 工程; Compare As reads 比较方式, where WinMerge's
重新比较 means "recompare"; the sides of a filter condition are
左操作数 and 右操作数 and its operator 运算符; Remove, in the folders
LibreMerge may open, reads 移除, as nothing is deleted; and the
messages read more naturally, three of them mending slips of WinMerge's
(the filter template message without its %2, the second path numbered
3, misplaced quotation marks). Two of WinMerge's labels lack the
opening parenthesis or the ampersand of their accelerator: fixed, and
said so in their notes.

The French catalog keeps WinMerge's French typography in LibreMerge's own
texts too: a space before a colon or a question mark, and the panes
named Gauche, Milieu and Droite. WinMerge's French gives no accelerator
to the six Compare 3-way items of the View menu, to the File menu's
Convert Line Endings, to "Go to Line", to the
search's "Don't wrap end of file" and to the Table page's delimiter, and
gives the two Copy All items of the Merge menu the same letter, so these
take one here.

## WinMerge behaviors corrected in LibreMerge's own code

Parts of WinMerge's editor are written again in `app/`, after upstream's
code. Where that code has an evident slip, the rewrite corrects it and
says so in a comment:

- Compare on the selection screen saves all of the compare options of
  the Options button's arrow, and opening a project takes all of the
  project's. Upstream (`COpenView::OnCompare`,
  `CMergeApp::LoadAndOpenProjectFile`) leaves "Ignore Missing Trailing
  EOL" and "Ignore Line Breaks" out of both, so what the menu or the
  project said of them never reached the comparison.
- Copy Filename, in the menu of the path bar over the panes, takes what
  follows the last slash of the pane's path. Upstream
  (`CFilepathEdit::OnContextMenuSelected`) looks for a backslash first,
  which is part of a name here: of `a\b.txt` it would copy `b.txt`.
- A custom temp folder (Options > System) that is left empty, or cannot
  be made, leaves the system's in use. Upstream (`CMergeApp::SetupTempPath`)
  joins this run's folder to the empty path, a folder relative to
  wherever the application runs from.
- Load Project on the selection screen takes the project's paths as
  Open Project does: its `%VAR%` variables expanded, a relative path made
  one in the project file's folder. Upstream (`COpenView::OnLoadProject`)
  puts them in the fields as written, so a relative path compared against
  the current folder instead of the project's.
- A change of Options > Editor > "Highlight syntax" colors each file by the
  types it opened with (`SetTextTypesByFileType`: a file whose extension
  gives none takes another pane's, XML by a declaration on the first
  line), a type chosen in View > Syntax Highlight or in the status bar
  kept. Upstream (`CMergeEditView::RefreshOptions`) takes each pane's own
  extension alone there, so such a file lost the type it opened with.
- The tab size of Options > Editor reaches the open comparisons as the
  dialog is accepted. Upstream sets it only as files load
  (`CMergeEditView::DocumentsLoaded`), so they kept the old size until
  reloaded.
- Tab with "Insert spaces" (`CCrystalEditView::OnEditTab`) inserts spaces
  up to the next tab stop from the cursor's column. Upstream counts from
  the cursor's character, which a tab before the cursor puts out of step.
- The auto-indent's brackets (`CCrystalEditView::OnEditOperation`) go by
  the columns too: with "Insert spaces" a level more takes the spaces up
  to the next tab stop from the indentation's column, and a level less (a
  closing bracket typed alone on its line, or Enter after one in a syntax
  with GNU's braces) takes the spaces back to the tab stop before it.
  Upstream counts the indentation's characters, which a tab among them
  puts out of step, and goes back by the distance to the next tab stop,
  so 5 spaces went back to 2 with a tab size of 4.
- The Codepage page leaves out the "Restart required." upstream writes
  under its two detection boxes (`IDD_PROPPAGE_CODEPAGE`): the detection
  applies to the next file opened, in WinMerge as well
  (`FileLocationGuessEncodings` reads `OPT_CP_DETECT` each time).
- Shift+Tab without a selection (`OnEditUntab`) goes back to the tab stop
  before the cursor counting columns as the cursor's column is counted.
  Upstream counts one per character there, so a wide character left the
  cursor off the tab stop.
- A copy by characters of a selection that spans several differences
  copies the first of them from the selection's start. Upstream
  (`CMergeDoc::CopyMultiplePartialList`) copies it whole when the
  selection starts on the file's first line, the text before the
  selection's start on that line included.
- Add to Line Filters in the pane menu switches the line filters on, as
  Add to Substitution Filters does with its own. Upstream
  (`CMergeEditView::OnAddToLineFilters`) only adds to the list, so with
  the filters off, their default, nothing changes on screen.
- A pattern of the drop-down of a pattern field (`WildcardDropList`, in
  Options > Compare > Table, Binary and Image and in Options > Editor >
  Syntax) comes back whole as the drop-down closes. Upstream copies each
  pattern into a buffer of 20 characters, so one longer than 19 was
  shown cut and, once a pattern was clicked, saved cut.
- Ticking or unticking Options > Colors > Text's "Use customized text
  colors" puts the text colors back to their defaults. Upstream
  (`PropTextColors::OnDefaultsStandardColors`) puts every color of the
  editor back, the Syntax and Markers pages' too, which those pages go on
  showing as they were, and OK then saves the defaults.
- Options > Colors > System's Defaults take the system colors of the
  scheme of the mode in effect. Upstream (`PropSysColors::OnDefaults`)
  takes the light mode's scheme (`OPT_COLOR_SCHEME`) whatever the mode, so
  in dark mode they put the light scheme's, usually none, on a dark one.
- A color scheme picked shows its colors on the Colors pages, the other
  pages keeping what they were left with. Upstream
  (`CPreferencesDlg::OnColorSchemeChanged`) reads every page again, an
  unsaved change of theirs lost.

Where upstream falls back on Windows' line ending, LibreMerge falls back
on the one of macOS and Linux:

- A file without a line break and an untitled pane end their lines as
  Unix does; upstream's take Windows' (`CRLFSTYLE::DOS`). This decides
  too whether such a file is asked about as one whose lines end otherwise
  (`IDS_SUGGEST_IGNOREEOL`).
- In a file whose lines end in more than one way, a line typed in ends as
  the line it was split from, or as most of the file's lines; upstream's
  take Windows' ending (`GetDefaultEol` of `CRLFSTYLE::MIXED`).
- Auto Merge into a read-only pane (`-wm -am`) merges nothing and says
  0 merges, counting the conflicts, as the image comparison's
  `CopyDiff3Way` does. Upstream's `CMergeDoc::DoAutoMerge` copies with
  `ListCopy`, which the read-only buffer refuses in silence, and still
  reports every block as merged, changes the pane's encoding and line
  endings, and greys the command out.
- Auto Merge is offered again once the files are reloaded. Upstream
  resets `m_bAutoMerged` only when the last undo is undone, so after a
  reload (`OnFileReload`) the command stays greyed out in that window.
- `-al`, `-am` and `-ar` on two images do nothing, as on two text files.
  Upstream's `CMainFrame::ShowImgMergeDoc` runs `DoAutoMerge` for any
  number of panes, and two images get "Automatic merge completed" with
  three pane roles.

The command line (`app/CommandLine.*`) reads WinMerge's switches after
`MergeCmdLineInfo`, from the arguments as the shell splits them rather
than from one line of text:

- a switch starts with `-` only, since `/` starts a path; upstream also
  takes `/`;
- `-?` prints the switches on the terminal, where upstream opens its
  manual on that page;
- `-s`, `-s-`, `-sw`, `-g`, `-show-compare-as-menu` and
  `-set-usertasks-to-jumplist` belong to Windows (one instance, the
  Explorer's menu, the jump list) and are taken without effect;
- Qt's `--help` and `--version`, and LibreMerge's `--new`, keep working;
- `-noninteractive` runs on Qt's offscreen platform where it is there
  (the AppImage has it), so that it works without a display; a dialog
  shown alone (`-show-dialog`) is no unattended run, as upstream's usage
  is none;
- `-noprefs` and `-inifile` take every setting along, the recent
  comparisons and the window's state too, where upstream's take the
  options only; the INI file is Qt's;
- `-cfg` names the options of the Options pages that LibreMerge keeps
  under keys of its own by WinMerge's names as well
  (`app/Settings.cpp`);
- unattended, closing does not ask before closing several tabs: upstream
  answers that question Cancel and so never closes;
- unattended, `-o` takes the one modified side of a table or an image
  comparison too (after `-am`, say), as upstream's frames save it; it
  took the text comparison's only.

A folder comparison without its subfolders ("Include subfolders" off,
`-r-`) lists the top folders' items, a subfolder among them with no
result; opening one compares it in the same window (in a window of its
own with Ctrl held) and ".." goes back up, as `CDirView` does. Archives
compare with their subfolders whatever the option: going up out of an
archive's extracted folders, which upstream's temporary path contexts
handle, is not offered.

Options > Archive Support is WinMerge's `PropArchive`. With "Enable
archive file support" off, an archive compares as a file, as
`IsArchiveFile` answers then; with "Detect archive type from file
signature" on, the content decides instead of the extension, as
Merge7z's `GuessFormat` does, so a zip named `.bin` opens as a folder
and a text named `.zip` as a file. The signature is libarchive's, among
the formats LibreMerge opens by extension (zip, 7z, tar, and gzip,
bzip2, xz and zstd around a tar or a lone file), where 7-Zip probes all
of its own. The extraction unwraps a lone inner archive by its
signature whatever the options say, as upstream's `ShowDirDoc` turns
the probe on around `DecompressArchive`; the extension used to decide
it here, and a text named `.zip` alone in an archive failed the
extraction.

## Colors and color schemes

The views take their colors from WinMerge's color options
(`OptionsDiffColors`, `OptionsDirColors`, `OptionsSyntaxColors`,
`OptionsCustomColors`, with upstream's defaults), which a color scheme
fills as upstream's `COptionsMgr::ImportOptions` does: picked on Options >
Colors > Color Schemes, at startup and when the light or dark mode in
effect changes (`OPT_COLOR_MODE_EFFECTIVE`). The colors are used by
upstream's rules: a line's background and text in a difference
(`CMergeEditView::GetLineColors2`, the SNP colors of three files
included), the word differences (`GetAdditionalTextBlocks`), the margin
and its numbers (`DrawMargin`), the folder items by result
(`CDirView::GetColors`, `OPT_DIRCLR_USE_COLORS`), the location pane on
`COLORINDEX_WHITESPACE`, the hatch over the ghost lines of the text and
table panes and of the HTML report (`DrawSingleLine`, `DrawHatch`,
`OPT_DELETED_LINE_STYLE`, on as upstream's starts). Where Windows is in
upstream's way:

- `GetSysColor` (`ports/posix_compat.h`, the indexes in
  `ports/windows.h`) is answered by the application: the scheme's own
  system colors when it switches them on (`SysColorHook`), the Qt palette
  otherwise (`COLOR_WINDOW` its base, `COLOR_WINDOWTEXT` its text,
  `COLOR_BTNFACE` its window, and so on).
- A scheme's system colors go on the application palette on Linux, where
  LibreMerge already sets it, when their lightness agrees with the mode;
  upstream's hook recolors every window of the process. On macOS the
  native controls and the title bar keep the system's appearance, the
  light or dark the mode asks for.
- "Default text coloring" (`OPT_CLR_DEFAULT_TEXT_COLORING`) takes the text
  colors from the palette as they are drawn: upstream reads them once,
  when the options load, and so follows the system after a restart.
- "Follow system" asks the system's own appearance while a mode is fixed:
  `AppleInterfaceStyle` on macOS, the desktop portal on Linux.
- The user's schemes are kept in the application's data folder
  (`ColorSchemes` under QStandardPaths' AppDataLocation): there is no
  "My Documents" choice (`OPT_USERDATA_LOCATION`).
- A scheme is saved as upstream's `CIniOptionsMgr` writes it, the
  options saved into it in that order under `[WinMerge]`.
- The Colors pages choose a color in Qt's own color dialog rather than
  the platform's, which on macOS has no place for the sixteen custom
  colors that upstream's `ChooseColor` keeps in the options
  (`Options::CustomColors`) and a scheme saves.

## Item icons of the folder comparison

`app/diffimages` holds WinMerge's own icons of the folder comparison's
items, taken from `Src/res` at `700da377c` (GPL-2.0-or-later, the design
credited to WinMerge's contributors in its `Docs/Users/Contributors.txt`):
every image of `DiffImageListUtils::InitializeDiffImageList` but the web
page ones, as one PNG per size each `.ico` holds, the image of the most
colors of that size, pixel for pixel. Which image an item gets follows
`GetColImage`. Most were brought in by @KrokusPokus in PR #27; `aborted`
and `folderup_disable` came after, the same way. Their own README in that
folder says how they were converted.

## Deliberately excluded (and why)

- **All MFC GUI code** (`*Dlg`, `*Bar`, `*Menu`, `*View`, `*Frm`, `*Doc`, `Src/Common` widgets): MFC is Windows-only and non-redistributable. The UI is rebuilt in Qt.
- `Src/CompareEngines/ImageCompare.cpp`: thin wrapper around the WinIMerge Win32 DLL. LibreMerge keeps the engine Qt-free with a hook (`ports/image_compare_stub.cpp`) that the Qt app fills in with the ported image core at startup.
- `Src/FileTransform.cpp`: the plugins it runs are COM/ActiveX, Windows-only. `ports/file_transform_posix.cpp` carries over its pipeline parsing and its line expressions (the `le:` items, which a table comparison's Ignore This Column puts in the prediffer), run as unpackers, prediffers and aligners, and refuses a plugin by name; the built-in aligners (`PreventBlankLineMatch` and the others) are line expressions too, but they are reached by their names, which only the plugin loader resolves.
- WinMerge/tree-sitter-grammars' `build-grammars.ps1` (MSVC and PowerShell): the grammars build with CMake instead (see Tree-sitter grammars above).
- `Src/Common/ExConverter.cpp`: Windows' MLang (`IMultiLanguage2`) converts and detects encodings there. `ports/exconverter_icu.cpp` does both over ICU, and the Codepage page names ICU where upstream names mlang.dll: the detector's auto-select type keeps the most likely of ICU's matches in its language (Japanese, Korean, Simplified or Traditional Chinese), which mlang detects among. The codepages offered are those ICU converts, named as the engine's charset table names them, where mlang gives Windows' descriptions.
- `Src/PropertySystem.cpp`, `Src/HashCalc.cpp` and `Src/FilterEngine/FunctionNodeProperty.cpp`: the properties are the Windows Property System's (IPropertyStore, `PROPVARIANT`) and the hashes are computed with BCrypt. `ports/property_system_posix.cpp` keeps WinMerge's own ones, `Hash.MD5`, `Hash.SHA1` and `Hash.SHA256`, computed with Poco's digest engines (a file that cannot be read, or a folder, has a hash of no bytes, as upstream), and writes `prop()` again over them; any other name is not a property, as on upstream's 32-bit build. A `prop()` evaluated where the comparison has no property system (a file comparison's line filter) gives no value, where upstream dereferences it.
- `Src/TableProps.cpp`: it reads the Compare > Table patterns from WinMerge's options; LibreMerge keeps that page's settings in the Qt app, which answers `MakeTablePropertiesByFileName` through a hook (`ports/table_props_posix.cpp`).
- **frhed** (hex editor): GPL-2.0-**only**, incompatible with GPLv3 distribution. The binary comparison (`app/HexView.*`) is LibreMerge's own editor, written after the behavior of the heksedit control WinMerge embeds without taking any of its code; WinMerge's own `CHexMergeDoc`, `CHexMergeView` and `CHexMergeFrame` (GPL-2.0-or-later) are what `app/HexCompareView.*` follows.
- **7-Zip `Rar*` codecs**: unRAR license restriction is GPL-incompatible (archive support will use libarchive, without RAR).
- **winwebdiff**: depends on WebView2 (proprietary, Windows-only).
- **The merge result pane** (`Src/MergeDocResultPane.cpp`, WinMerge's
  #3515): not ported yet. Merge > Auto Merge and `-al`, `-am`, `-ar`
  work as upstream's do with `Settings/MergeResultPaneEnabled` off, the
  destination pane taking the merge, and Start Merge Session is not
  offered.
- `*.vcxitems` / `*.sln`: Visual Studio build files, replaced by CMake.
- `Src/ProjectFile.{cpp,h}`: written again in `app/ProjectFile.*` over Qt's
  XML stream classes, with upstream's elements in upstream's order and its
  rules for what is written. The unpacker, prediffer and aligner elements are left
  out, and so is the Plugins row of Options > Project (`OptionsProject`
  keeps its settings): the plugins are COM (see `FileTransform.cpp`).

## Local modification policy

- Original copyright and SPDX headers are never removed.
- Portability changes are kept as small and mechanical as possible, marked in code where non-obvious, and summarized below — so the engine can be diffed against (and eventually contributed back to) upstream.

### Modifications so far

All vendored-file changes are `_WIN32`/`_UNICODE` guards or portable fixes,
kept small so the engine stays diffable against upstream. The build also
force-includes `ports/posix_compat.h` on POSIX (MSVC/Win32 name mapping),
so most portability lives outside the vendored files entirely.

**Guarded includes/sections** (`#ifdef _WIN32` around windows.h and
Windows-only code paths): `diffutils/src/util.c`, `unicoder.cpp`,
`UniFile.cpp` (GetCompressedFileSize fallback), `OptionsMgr.cpp`,
`stringdiffs.cpp`, `DirTravel.cpp`, `TempFile.cpp`
(WMrunning via kill() on POSIX), `FolderStats.cpp` (+ POSIX readdir
branch), `DirScan.cpp` (Plugins/MergeAppCOMClass), `DiffWrapper.cpp`
(SyntaxColors include, ToWindowsPath call), `DiffContext.cpp`
(CVersionInfo), `FileFlags.cpp`, `Exceptions.h` came pre-guarded.

**winimerge (`engine/Externals/winimerge`):**
- `ImgDiffBuffer.hpp` (`DataForDiff`): `LM_IMAGE_SCANLINES_TOPDOWN` branch —
  the Qt image backend stores scanlines top-down and contiguous, so
  `reverse()` is a no-op and `data()` starts at row 0 (FreeImage stores
  bottom-up, which is what the original flip-then-walk trick compensated)
- `Diff.hpp` (`xdl_prepare_ctx`): the `const Data& data` declaration moved
  above the first `goto` — Clang/GCC reject a jump that bypasses the
  initialization of a reference; MSVC accepted it

**POSIX additions inside vendored files:**
- `DirTravel.cpp`: POSIX `LoadFiles` (readdir + fnmatch + stat)
- `FolderStats.cpp`: POSIX `ScanFolder`
- `cio.h`: `ssize_t` alias in the POSIX branch
- `cio.cpp`: POSIX branch fixes — `tfopen_s` was misnamed `fopen_s`, and
  both open helpers returned stale errno on success (upstream bug in a
  branch that never compiled before)
- `TFile.h`: `wpath()` accessor on POSIX (returns the narrow path)
- `DirScan.cpp`: the compare `ThreadPool` asks for an 8 MiB stack on
  POSIX. Upstream's workers get Windows' 1 MiB default, and
  `BinaryCompare` keeps two 256 KiB read buffers on the stack; macOS
  gives secondary threads 512 KiB, so on Intel Macs any folder compare
  reaching `BinaryCompare` overflowed (arm64 had about 12 KiB to spare)
- `diffutils/src/util.c` (`message5`): no console output on POSIX.
  diff(1)'s messages, such as "Binary files ... differ" for every binary
  pair of a folder compare, went nowhere in WinMerge's windowed app but
  reach the terminal a POSIX app was started from
- `paths.h`: `/dev/null` as the native null device, `/` trailing slash,
  `constexpr const` fix
- `unicoder.cpp`: the conversion pivot uses `xchar_t` (UTF-16 code unit:
  `wchar_t` on Windows, `char16_t` elsewhere) with the ports-layer ICU
  API — Win32 casts packed UTF-16LE buffers to `wchar_t*`, which only
  works when `wchar_t` is 2 bytes; POSIX normalization/case-mapping route
  to ICU (`ports/normalize_icu.cpp`). `maketstring`'s 8-bit branch
  converts a line to UTF-8 (`GetACP()`) on POSIX, not to the default
  codepage: that branch is the old ANSI build's, where a `String` was in
  the default codepage, and with a default other than UTF-8 a file's
  bytes went into the text unconverted
- `UniFile.cpp` (`UniMemFile::ReadString`): a UTF-8 lead byte that the
  end of the file or a byte that does not continue it cuts short reads
  as one bad byte, `?`, as upstream reads the other bad bytes. Upstream
  took the bytes after it into the character, or ended the line at the
  end of the file without it, so a file that is not valid UTF-8 read in
  UTF-8, the default codepage here, lost the characters after each of
  its 8-bit bytes. A UTF-8 file's line goes into the `String` as it is
  (UTF-8 too on POSIX), its bad bytes `?`, rather than a character at a
  time; and in UTF-16 a surrogate pair is one character, where
  upstream's `wchar_t` `String` takes the two halves as they come and
  one at a time into UTF-8 each became `?`
- `unicoder.cpp` (`maketchar`): on POSIX a code point is written out in
  UTF-8 at once. Upstream's ANSI branch converted it into a buffer of
  three bytes, which a 3-byte UTF-8 character fills without the zero
  after it, so CJK text, `€` or curly quotes in a UTF-16 file or a UTF-8
  file with a BOM picked up whatever followed on the stack (seen on
  Linux), and it opened a converter for every character
- `stringdiffs.cpp`: UTF-8 character break iterator
  (`ports/lm_utf8_break.h`) replaces the UChar-based one when tchar_t is
  char
- `DiffWrapper.cpp`: static `linelen` renamed `linelen_dw` (collides with
  coretools under tchar_t == char)
- `DiffWrapper.cpp` (the patch file, Tools > Generate Patch):
  `SetCreatePatchFile` turns `/` into `\` on Windows only (elsewhere it
  made the path one that does not open); the "Include command line" line
  prints its switches with `%s` where `String` is `char` (`%S` is a wide
  string there, undefined with a narrow one); and a side read from the
  null device gets no time, the epoch, as Windows' `NUL` gives it
  (`/dev/null` answers with the device node's)
- `PatchHTML.cpp`: the HTML patch's title is "LibreMerge File Compare
  Report"
- `diffutils/src/io.c`: `isnulldev` also knows `/dev/null` off Windows
  (a side of a patch with no file; a character device, it failed an
  assertion meant for pipes)
- `Logger.h/.cpp`: `std::string` overload is `_UNICODE`-only (same
  signature as `String` otherwise)
- `UnicodeString.h`: `%lld`/`%llu` instead of MSVC `%I64d`/`%I64u` on
  POSIX; `UnicodeString.cpp` `format_arg_list` handles both truncation
  conventions and copies the va_list per attempt
- `OptionsMgr.h`: declares `GetOptionsMgr()` (upstream gets it from the
  MFC app layer)

**`TreeSitterParser.{h,cpp}`** (WinMerge's Tree-sitter bridge): the wide
strings become `String`, `tchar_t` and `_T()` (the same types on Windows),
so the text goes to Tree-sitter in the editor's encoding, UTF-8 here, and
its byte offsets count `sizeof(tchar_t)` per character; on POSIX the
grammar modules are `tree-sitter-<language>.so`, loaded with `dlopen()`,
the folder is listed with `std::filesystem` and the default one is next
to the program (`env::GetProgPath()`). Two things it does unlike the
Tree-sitter hosts its queries are written for are corrected (marked
`LibreMerge:` in the code):
- the queries' text predicates (`#eq?`, `#match?`, `#any-of?`, with their
  `not-` and `any-` forms) are checked, so a pattern colors only the nodes
  it names; upstream reads `#set!` alone, and javascript's rule for
  `require` gave every TypeScript identifier the function color
- of captures starting together, or going on together into a line, the
  inner one colors; upstream lets the higher color win there, so only `a`
  of a properties key `a.b` took the key's color, and the text of a TOML
  multi-line string took its key's (the outer capture's color coming back
  where an inner one ends, and a chunk of the cache writing only its own
  lines, LibreMerge's own until 2026-10, are upstream's since `29ede74ed`)

**Portable fixes (bugs on all platforms, hidden by Win32 behavior):**
- `DirItem::SetFile`: no longer appends a trailing dot to extensionless
  filenames (Win32 strips trailing dots at open time, POSIX does not)
- `strdiff::Compare`: result normalized to -1/0/1 (libc++/libstdc++
  return the character difference; MSVC returns the sign)
- `FileFilterHelper.cpp` / `FileFilter.cpp`: filter match paths
  canonicalized with `paths::ToWindowsPath` — `.flt` regexes use `\\` as
  the separator and existing filters keep working unchanged

**Upstream slips corrected in vendored files** (marked `LibreMerge:` in
the code):
- `RenameMoveDetection::RemoveItemFromGroup`: of the items in a folder
  taken out of its set of renamed or moved items, those in no set
  (`renameMoveGroupId` -1) are passed over; upstream indexes the sets
  with -1 for them, so removing a renamed folder that holds such items
  read before the start of the list.

**Test-suite adaptations** are listed in the commit history; the most
notable is that upstream `paths_test.cpp` (Windows path semantics) is
compiled only on Windows, with `paths_posix_test.cpp` covering the POSIX
implementation.
