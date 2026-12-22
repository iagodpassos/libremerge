// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

class QWidget;

namespace lm
{

enum class DiffImage;

/** CFileCmpReport::Options (SetReportOptions): what every file report
    takes from the program. */
struct FileReportOptions
{
	bool includeAllImagePages = true;
	bool darkMode = false;
	double fontSize = 10.0; ///< the compare font's points, without zoom
};
FileReportOptions fileReportOptions();

/** ReportContext: the page as it is written, the comparison's place in
    it, and the folder its pictures go to. */
struct ReportContext
{
	QString *out = nullptr;
	int index = 0;
	bool includeAllImagePages = true;
	QString outputDirectory;
};

/** IMergeDoc::DocumentType of an open comparison. */
enum class ReportDocType
{
	Unknown,
	Text,
	Table,
	Binary,
	Image,
};
ReportDocType reportDocType(const QWidget *view);
/** The comparison as the report's dialog lists it: its tab's title and
    its icon (DiffImageListUtils::GetDiffImageIndex). */
QString reportItemTitle(const QWidget *view);
DiffImage reportItemImage(const QWidget *view);

/** CFileCmpReport::GenerateDocumentReport: one HTML page of the
    comparisons given, in their order, a table of contents above them
    when there are more than one; pictures in "<report>.files". */
bool writeFileReport(const QList<QWidget *> &views, const QString &path,
	const FileReportOptions &options, QString *error);
/** CFileCmpReport::CopyToClipboard: the page as a file, as text and as
    HTML. */
bool copyFileReportToClipboard(const QString &path, QString *error);

/** How a pair or a trio of files compares, as ShowAutoMergeDoc decides
    (MainWindow::openFileComparison's order). */
enum class FileComparisonKind
{
	Text,
	Table,
	Image,
	Binary,
};
FileComparisonKind fileComparisonKind(const QStringList &paths, bool forceText = false);
/** A comparison opened out of sight for a report (the folder report's
    file reports): null with the reason when it does not open. */
std::unique_ptr<QWidget> openReportComparison(const QStringList &paths, QString *error);

// --- CCrystalTextView's HTML, for the text and table comparisons ---

namespace report
{

// SyntaxColors' indices and flags (COLORINDEX_*)
enum ColorIndex
{
	None = 0,
	Whitespace = 1,
	Bkgnd = 2,
	NormalText = 3,
	SelMargin = 4,
	SelBkgnd = 5,
	SelText = 6,
	HighlightBkgnd1 = 14,
	HighlightText1 = 15,
	HighlightBkgnd2 = 16,
	HighlightText2 = 17,
	HighlightBkgnd3 = 18,
	HighlightBkgnd4 = 19,
	MarkerBkgnd0 = 22,
};
constexpr int kIntermediateColor = 0x40000000;
constexpr int kApplyForce = static_cast<int>(0x80000000u);
constexpr int kColorMask = static_cast<int>(0xC0000000u);

/** TEXTBLOCK: from a position of the line on, its colors. */
struct TextBlock
{
	int pos = 0;
	int color = None;
	int bgColor = None;
};
using TextBlocks = std::vector<TextBlock>;

/** CCrystalTextView::MergeTextBlocks. */
TextBlocks mergeTextBlocks(const TextBlocks &blocks1, const TextBlocks &blocks2);
/** GetWhitespaceTextBlocks over a line's characters. */
TextBlocks whitespaceTextBlocks(const QString &line, int lineLength);
/** CEColor::GetIntermediateColor. */
QColor intermediateColor(const QColor &a, const QColor &b, float ratio);
/** CMergeEditView::GetColor: the scheme's, the word differences' and the
    markers' colors. */
QColor colorOf(int colorIndex);
/** GetHTMLStyles: the classes of every color pair, and the line
    numbers' and column names'; with the ghost lines hatched
    (OPT_DELETED_LINE_STYLE), td.gl's stripes. */
QString htmlStyles();
/** GetHTMLAttribute: a class when the line has no colors of its own, a
    style otherwise, which a ghost line's cell follows with class="gl". */
QString htmlAttribute(int colorIndex, int bgColorIndex, const QColor &text,
	const QColor &background, bool ghostLine = false);
/** GetColumnName: A, B, ... Z, AA, ... */
QString columnName(int column);

/** A view line as GetHTMLLine reads it. */
struct HtmlLine
{
	QString chars;       ///< the line, its line ending as one more character
	int length = 0;      ///< what of it shows (GetViewableLineLength)
	int textLength = 0;  ///< without the line ending
	QString eolGlyph;    ///< what the line ending shows as
	int tabSize = 4;
	bool viewTabs = false;
	bool viewEols = false;
	QColor text;         ///< the line's colors (GetLineColors), none invalid
	QColor background;
	bool ghost = false;  ///< LF_GHOST
	TextBlocks blocks;
	// the table's
	bool table = false;
	QChar delimiter;
	QChar quote;
	int columnCount = 1;
	int columnCountMax = 1;
};
/** CMarkdown::Entities. */
QString entitiesOf(const QString &text);
/** paths::urlEncodeFileName: % and # only. */
QString urlEncodedFileName(const QString &name);
/** MergeTextFormatter::GetReportTitleString: a pane's description, else
    its file. */
QString reportPaneTitle(const QString &description, const QString &path);
/** title-left, title-middle or title-right. */
QString reportTitleClass(int pane, int paneCount);

/** CCrystalTextView::GetHTMLLine. */
QString htmlLine(const HtmlLine &line, const QString &tag);
/** EscapeHTML, its state running on across a line's spans. */
QString escapeHtml(const QString &text, bool *lastCharSpace, int *nonbreakChars);

} // namespace report

} // namespace lm
