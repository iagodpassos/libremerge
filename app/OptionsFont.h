// SPDX-License-Identifier: GPL-3.0-or-later
// WinMerge's two fonts (Options::Font, OptionsFont.cpp) and the zoom of
// its text (OPT_VIEW_ZOOM), kept in the options manager under upstream's
// keys, so that an options file carries them as WinMerge's does.
#pragma once

#include <QFont>
#include <QObject>

namespace lm
{

/** The font of the file comparisons, of their text panes and tables and
    of their reports (OPT_FONT_FILECMP, "Font/"), and the one of the
    folder comparisons' lists (OPT_FONT_DIRCMP, "FontDirCompare/"). */
enum class FontType
{
	File,
	Folder
};

/** Options::Font::Init: both fonts' keys with their defaults. The files'
    is the system's fixed-pitch font, where upstream takes the code page's
    (Courier New at 12 points); the folders' is the list's own font, as
    upstream's is the menu's. And the zoom, a thousand by default. */
void initFontOptions();
/** Before the options are read: the absolute size LibreMerge kept for the
    text ("FileCompare/FontPointSize", relative to the system's fixed-pitch
    font) turned into the zoom upstream keeps (OPT_VIEW_ZOOM). */
void migrateZoomSetting();

/** The font a comparison takes (Options::Font::Load): the one picked with
    View > Select Font (OPT_FONT_USECUSTOM), or else the default. */
QFont font(FontType type);
bool customFont(FontType type);
/** The default, which Use Default Font puts back. */
QFont defaultFont(FontType type);
/** CMainFrame::OnViewSelectfont: the font picked, kept as the one in
    effect (Options::Font::Save with bUseCustom), and the comparisons of
    its type told. */
void saveFont(FontType type, const QFont &font);
/** CMainFrame::OnViewUsedefaultfont: the default kept again (Reset, Load
    and Save, not custom), and the comparisons told. */
void useDefaultFont(FontType type);

/** OPT_VIEW_ZOOM, the text's size over the font's in thousandths, which
    the text, the table and the binary comparisons share. */
int viewZoom();
void saveViewZoom(int zoom);
/** A file comparison's font at the zoom, as CMergeEditView's
    OnInitialUpdate sizes it. */
QFont zoomedFont(const QFont &font);
/** CMergeEditView::ZoomText: the file comparison's font a point larger or
    smaller than the size shown (two points at least), or its own size for
    none, with that size over the font's kept as the zoom. */
QFont zoomText(qreal shownPointSize, int amount);

/** What tells the open comparisons a font changed (UpdateFont). */
class FontWatch : public QObject
{
	Q_OBJECT
public:
	static FontWatch *instance();

signals:
	void changed(lm::FontType type);
};

} // namespace lm
