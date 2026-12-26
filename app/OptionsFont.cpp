// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "OptionsFont.h"

#include <QFontDatabase>
#include <QFontInfo>
#include <QSettings>
#include <QTreeWidget>

#include "OptionsDef.h"
#include "OptionsMgr.h"

namespace
{

// LOGFONT's values upstream's defaults have (InitializeLogFont):
// OUT_STRING_PRECIS, CLIP_STROKE_PRECIS and DRAFT_QUALITY; ANSI_CHARSET
// for the files' (the code page's, Western's) and DEFAULT_CHARSET for the
// folders'; FIXED_PITCH with FF_MODERN, and VARIABLE_PITCH with FF_SWISS
constexpr int kOutStringPrecis = 1;
constexpr int kClipStrokePrecis = 2;
constexpr int kDraftQuality = 1;
constexpr int kAnsiCharset = 0;
constexpr int kDefaultCharset = 1;
constexpr int kFixedPitchModern = 0x31;
constexpr int kVariablePitchSwiss = 0x22;
constexpr int kDefaultPitch = 0;
// the dots an inch of LOGFONT's height: Windows' 96, for a file of
// options that WinMerge reads
constexpr int kLogPixelsY = 96;

const QString kOldZoomKey = QStringLiteral("FileCompare/FontPointSize");

String optionName(lm::FontType type)
{
	return type == lm::FontType::File ? OPT_FONT_FILECMP : OPT_FONT_DIRCMP;
}

/** A font's size in whole points, as LOGFONT keeps it, one at least. */
int pointsOf(const QFont &font)
{
	qreal points = font.pointSizeF();
	if (points <= 0 && font.pixelSize() > 0)
		points = font.pixelSize() * 72.0 / kLogPixelsY;
	return qMax(1, qRound(points));
}

/** LOGFONT's lfHeight for a size in points: the character height in
    pixels, negative. */
int heightOf(int points)
{
	return -qRound(points * static_cast<qreal>(kLogPixelsY) / 72);
}

/** A font's size in points, measured for one given in pixels. */
qreal pointSizeOf(const QFont &font)
{
	return font.pointSizeF() > 0 ? font.pointSizeF() : QFontInfo(font).pointSizeF();
}

int pitchAndFamilyOf(const QFont &font)
{
	return QFontInfo(font).fixedPitch() ? kFixedPitchModern : kVariablePitchSwiss;
}

void initFont(COptionsMgr *mgr, const String &name, const QFont &font, int charSet,
	int pitchAndFamily)
{
	const int points = pointsOf(font);
	mgr->InitOption(name + OPT_FONT_USECUSTOM, false);
	mgr->InitOption(name + OPT_FONT_POINTSIZE, points, 1, 72);
	mgr->InitOption(name + OPT_FONT_HEIGHT, heightOf(points));
	mgr->InitOption(name + OPT_FONT_ESCAPEMENT, 0);
	mgr->InitOption(name + OPT_FONT_ORIENTATION, 0);
	mgr->InitOption(name + OPT_FONT_WEIGHT, static_cast<int>(font.weight()));
	mgr->InitOption(name + OPT_FONT_ITALIC, font.italic());
	mgr->InitOption(name + OPT_FONT_UNDERLINE, font.underline());
	mgr->InitOption(name + OPT_FONT_STRIKEOUT, font.strikeOut());
	mgr->InitOption(name + OPT_FONT_CHARSET, charSet);
	mgr->InitOption(name + OPT_FONT_OUTPRECISION, kOutStringPrecis);
	mgr->InitOption(name + OPT_FONT_CLIPPRECISION, kClipStrokePrecis);
	mgr->InitOption(name + OPT_FONT_QUALITY, kDraftQuality);
	mgr->InitOption(name + OPT_FONT_PITCHANDFAMILY, pitchAndFamily);
	mgr->InitOption(name + OPT_FONT_FACENAME, font.family().toStdString());
}

/** Options::Font::Save: every value of the font kept, and whether it is
    one picked. The character set and the precisions are left as they
    are: Qt has none of them. */
void saveValues(lm::FontType type, const QFont &font, bool custom)
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr)
		return;
	const String name = optionName(type);
	const int points = pointsOf(font);
	mgr->SaveOption(name + OPT_FONT_USECUSTOM, custom);
	mgr->SaveOption(name + OPT_FONT_POINTSIZE, points);
	mgr->SaveOption(name + OPT_FONT_HEIGHT, heightOf(points));
	mgr->SaveOption(name + OPT_FONT_ESCAPEMENT, 0);
	mgr->SaveOption(name + OPT_FONT_ORIENTATION, 0);
	mgr->SaveOption(name + OPT_FONT_WEIGHT, static_cast<int>(font.weight()));
	mgr->SaveOption(name + OPT_FONT_ITALIC, font.italic());
	mgr->SaveOption(name + OPT_FONT_UNDERLINE, font.underline());
	mgr->SaveOption(name + OPT_FONT_STRIKEOUT, font.strikeOut());
	mgr->SaveOption(name + OPT_FONT_CHARSET);
	mgr->SaveOption(name + OPT_FONT_OUTPRECISION);
	mgr->SaveOption(name + OPT_FONT_CLIPPRECISION);
	mgr->SaveOption(name + OPT_FONT_QUALITY);
	mgr->SaveOption(name + OPT_FONT_PITCHANDFAMILY, pitchAndFamilyOf(font));
	mgr->SaveOption(name + OPT_FONT_FACENAME, font.family().toStdString());
}

} // namespace

namespace lm
{

QFont defaultFont(FontType type)
{
	if (type == FontType::File)
		return QFontDatabase::systemFont(QFontDatabase::FixedFont);
	// the font a folder comparison's list has of its own
	static const QFont list = []() {
		QTreeWidget probe;
		return probe.font();
	}();
	return list;
}

void initFontOptions()
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr)
		return;
	initFont(mgr, OPT_FONT_FILECMP, defaultFont(FontType::File), kAnsiCharset, kFixedPitchModern);
	initFont(mgr, OPT_FONT_DIRCMP, defaultFont(FontType::Folder), kDefaultCharset, kDefaultPitch);
	// OptionsInit's range
	mgr->InitOption(OPT_VIEW_ZOOM, 1000, 100, 8000);
}

void migrateZoomSetting()
{
	QSettings settings;
	if (!settings.contains(kOldZoomKey))
		return;
	const qreal size = settings.value(kOldZoomKey).toReal();
	settings.remove(kOldZoomKey);
	const QString zoomKey = QString::fromStdString(OPT_VIEW_ZOOM);
	const qreal standard = pointSizeOf(defaultFont(FontType::File));
	if (size > 0 && standard > 0 && !settings.contains(zoomKey))
		settings.setValue(zoomKey, qRound(size * 1000 / standard));
}

bool customFont(FontType type)
{
	COptionsMgr *mgr = GetOptionsMgr();
	return mgr != nullptr && mgr->GetBool(optionName(type) + OPT_FONT_USECUSTOM);
}

QFont font(FontType type)
{
	// the values a font not picked has are the default's (Use Default Font
	// keeps them so), which here is the system's, read again
	if (!customFont(type))
		return defaultFont(type);
	COptionsMgr *mgr = GetOptionsMgr();
	const String name = optionName(type);
	QFont result(QString::fromStdString(mgr->GetString(name + OPT_FONT_FACENAME)));
	// the size in points, or else the height (Options::Font::Load)
	int points = mgr->GetInt(name + OPT_FONT_POINTSIZE);
	if (points <= 0)
		points = qRound(-mgr->GetInt(name + OPT_FONT_HEIGHT) * 72.0 / kLogPixelsY);
	result.setPointSizeF(points > 0 ? points : defaultFont(type).pointSizeF());
	// FW_DONTCARE (0) is the normal weight
	const int weight = mgr->GetInt(name + OPT_FONT_WEIGHT);
	result.setWeight(static_cast<QFont::Weight>(weight > 0 ? qBound(1, weight, 1000) : 400));
	result.setItalic(mgr->GetBool(name + OPT_FONT_ITALIC));
	result.setUnderline(mgr->GetBool(name + OPT_FONT_UNDERLINE));
	result.setStrikeOut(mgr->GetBool(name + OPT_FONT_STRIKEOUT));
	// a fixed-pitch face that this system lacks (a file of WinMerge's
	// options may name Consolas) falls back to another fixed-pitch one
	if ((mgr->GetInt(name + OPT_FONT_PITCHANDFAMILY) & 0x3) == (kFixedPitchModern & 0x3))
	{
		result.setStyleHint(QFont::TypeWriter);
		result.setFixedPitch(true);
	}
	return result;
}

void saveFont(FontType type, const QFont &font)
{
	saveValues(type, font, true);
	emit FontWatch::instance()->changed(type);
}

void useDefaultFont(FontType type)
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr != nullptr)
	{
		const String name = optionName(type);
		for (const String &key : { OPT_FONT_POINTSIZE, OPT_FONT_HEIGHT, OPT_FONT_ESCAPEMENT,
				OPT_FONT_ORIENTATION, OPT_FONT_WEIGHT, OPT_FONT_ITALIC, OPT_FONT_UNDERLINE,
				OPT_FONT_STRIKEOUT, OPT_FONT_CHARSET, OPT_FONT_OUTPRECISION,
				OPT_FONT_CLIPPRECISION, OPT_FONT_QUALITY, OPT_FONT_PITCHANDFAMILY,
				OPT_FONT_FACENAME })
			mgr->Reset(name + key);
	}
	saveValues(type, defaultFont(type), false);
	emit FontWatch::instance()->changed(type);
}

int viewZoom()
{
	COptionsMgr *mgr = GetOptionsMgr();
	const int zoom = mgr != nullptr ? mgr->GetInt(OPT_VIEW_ZOOM) : 1000;
	return zoom > 0 ? zoom : 1000;
}

void saveViewZoom(int zoom)
{
	if (COptionsMgr *mgr = GetOptionsMgr())
		mgr->SaveOption(OPT_VIEW_ZOOM, zoom);
}

QFont zoomedFont(const QFont &font)
{
	QFont zoomed = font;
	zoomed.setPointSizeF(pointSizeOf(font) * viewZoom() / 1000.0);
	return zoomed;
}

QFont zoomText(qreal shownPointSize, int amount)
{
	QFont result = font(FontType::File);
	const qreal own = pointSizeOf(result);
	const qreal size = amount == 0 ? own : qMax<qreal>(2.0, shownPointSize + amount);
	result.setPointSizeF(size);
	saveViewZoom(qRound(size * 1000 / own));
	return result;
}

FontWatch *FontWatch::instance()
{
	static FontWatch watch;
	return &watch;
}

} // namespace lm
