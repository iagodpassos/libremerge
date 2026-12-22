// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"

#include "FileReport.h"
#include "BinaryFiles.h"
#include "ColorSettings.h"
#include "DiffTextEdit.h"
#include "EngineOptions.h"
#include "FileCompareView.h"
#include "FindText.h"
#include "HexCompareView.h"
#include "Icons.h"
#include "ImageCompareView.h"
#include "ImageFormats.h"
#include "OptionsDialog.h"
#include "SyntaxHighlighter.h"
#include "TableCompareView.h"
#include "TableFiles.h"
#include "Theme.h"

#include "DiffList.h"
#include "OptionsDef.h"
#include "OptionsMgr.h"

#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHash>
#include <QMimeData>
#include <QTextBlock>
#include <QTextDocument>
#include <QUrl>

#include <algorithm>
#include <array>
#include <cstdint>

namespace
{

using lm::report::TextBlock;
using lm::report::TextBlocks;
namespace R = lm::report;

/** The table's key of a cell that differs (TableCompareView's). */
quint64 tableCellKey(int row, int column)
{
	return (static_cast<quint64>(static_cast<quint32>(row)) << 32) | static_cast<quint32>(column);
}

/** CMarkdown::Entities. */
QString entities(const QString &text)
{
	QString out;
	out.reserve(text.size());
	for (const QChar c : text)
	{
		switch (c.unicode())
		{
		case '&': out += QStringLiteral("&amp;"); break;
		case '"': out += QStringLiteral("&quot;"); break;
		case '\'': out += QStringLiteral("&apos;"); break;
		case '<': out += QStringLiteral("&lt;"); break;
		case '>': out += QStringLiteral("&gt;"); break;
		default: out += c; break;
		}
	}
	return out;
}

/** paths::urlEncodeFileName. */
QString urlEncodeFileName(QString name)
{
	name.replace(QLatin1Char('%'), QStringLiteral("%25"));
	name.replace(QLatin1Char('#'), QStringLiteral("%23"));
	return name;
}

/** A color as WinMerge holds it: none (CLR_NONE) is 0xFFFFFFFF, white
    where it is written. */
QColor rgbOf(const QColor &color)
{
	return color.isValid() ? color : QColor(255, 255, 255);
}

QString hex(const QColor &color)
{
	const QColor c = rgbOf(color);
	return QString::asprintf("#%02x%02x%02x", c.red(), c.green(), c.blue());
}

/** GetCharCellCountFromChar: two cells for the wide characters. */
int cellCount(char32_t cp)
{
	return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF && cp != 0x303F)
			|| (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF)
			|| (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFF60)
			|| (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x1F300 && cp <= 0x1F64F)
			|| (cp >= 0x1F900 && cp <= 0x1F9FF) || (cp >= 0x20000 && cp <= 0x3FFFD)
		? 2 : 1;
}

/** CCrystalTextView::ExpandChars, from a block's start (nActualOffset 0:
    tab stops count from there). */
QString expandChars(const R::HtmlLine &line, int offset, int count)
{
	QString out;
	if (count <= 0 || offset < 0)
		return out;
	const QString &chars = line.chars;
	const int end = std::min(static_cast<int>(chars.size()), offset + count);
	const int tabSize = std::max(1, line.tabSize);
	bool slow = line.viewTabs || line.viewEols;
	for (int i = offset; i < end && !slow; ++i)
	{
		const ushort c = chars.at(i).unicode();
		if (c == '\t' || (c <= 0x1F && c != '\r' && c != '\n'))
			slow = true;
	}
	int curPos = 0;
	for (int i = offset; i < end;)
	{
		const QChar c = chars.at(i);
		if (slow)
		{
			if (c == QLatin1Char('\t'))
			{
				int spaces = line.table ? 1 : tabSize - curPos % tabSize;
				if (line.viewTabs)
				{
					out += QChar(0xBB);
					++curPos;
					--spaces;
				}
				for (; spaces > 0; --spaces, ++curPos)
					out += QLatin1Char(' ');
				++i;
				continue;
			}
			if (c == QLatin1Char(' ') && line.viewTabs)
			{
				out += QChar(0xB7);
				++curPos;
				++i;
				continue;
			}
			if (c == QLatin1Char('\r') || c == QLatin1Char('\n'))
			{
				// the line ending, as the view shows it
				if (line.viewEols && i >= line.textLength)
				{
					out += line.eolGlyph;
					curPos += line.eolGlyph.size();
				}
				++i;
				continue;
			}
			if (c.unicode() <= 0x1F)
			{
				out += QLatin1Char('\t') + QString::asprintf("%02X", c.unicode());
				curPos += 3;
				++i;
				continue;
			}
		}
		char32_t cp = c.unicode();
		int length = 1;
		if (c.isHighSurrogate() && i + 1 < end && chars.at(i + 1).isLowSurrogate())
		{
			cp = QChar::surrogateToUcs4(c, chars.at(i + 1));
			length = 2;
		}
		curPos += cellCount(cp);
		out += chars.mid(i, length);
		i += length;
	}
	return out;
}

const int kNonbreakLimit = 40; // nScreenChars, fixed upstream

/** One span of a line (MakeSpan). */
QString makeSpan(const TextBlock &block, const QString &expanded, const R::HtmlLine &line,
	bool *lastCharSpace, int *nonbreakChars)
{
	return QStringLiteral("<span ")
		+ R::htmlAttribute(block.color, block.bgColor, line.text, line.background)
		+ QStringLiteral(">") + R::escapeHtml(expanded, lastCharSpace, nonbreakChars)
		+ QStringLiteral("</span>");
}

QString cellOpen(const R::HtmlLine &line, const QString &tag, int column)
{
	QString out = QLatin1Char('<') + tag + QLatin1Char(' ');
	if (column + 1 == line.columnCount && line.columnCountMax - column > 1)
		out += QStringLiteral("colspan=\"%1\" ").arg(line.columnCountMax - column);
	// the first cell of a ghost line is the one marked, as upstream's
	return out + R::htmlAttribute(R::NormalText, R::Bkgnd, line.text, line.background,
			column == 0 && line.ghost)
		+ QStringLiteral("><code>");
}

/** The fields of a table's line, as the view's buffer counts them: at
    every delimiter outside quotes (GetColumnCount). */
std::vector<std::pair<int, int>> fieldRanges(const QString &line, QChar delimiter, QChar quote)
{
	std::vector<std::pair<int, int>> ranges;
	bool inQuote = false;
	int start = 0;
	for (int i = 0; i < line.size(); ++i)
	{
		const QChar c = line.at(i);
		if (!inQuote && c == delimiter)
		{
			ranges.emplace_back(start, i);
			start = i + 1;
		}
		else if (c == quote)
			inQuote = !inQuote;
	}
	ranges.emplace_back(start, static_cast<int>(line.size()));
	return ranges;
}

/** The title of a pane (MergeTextFormatter::GetReportTitleString): its
    description, else its file. */
QString paneTitle(const QString &description, const QString &path)
{
	return !description.isEmpty() ? description : QDir::toNativeSeparators(path);
}

QString titleClass(int pane, int paneCount)
{
	return pane == 0 ? QStringLiteral("title-left")
		: pane == paneCount - 1 ? QStringLiteral("title-right")
		: QStringLiteral("title-middle");
}

/** The line-number cell (both branches of CMergeDoc::GenerateReport):
    the number when the line has one; in the first pane, an anchor where a
    run of different or filler lines starts. */
QString lineNumberCell(int pane, bool startsDiff, int lineNumber, int cmpIdx, int *nDiff)
{
	QString tag = QStringLiteral("<td class=\"ln\">");
	if (pane == 0 && startsDiff)
	{
		++*nDiff;
		const QString anchor = QStringLiteral("d%1_%2").arg(cmpIdx).arg(*nDiff);
		tag += QStringLiteral("<a id=\"%1\" href=\"#%1\">%2</a>").arg(anchor,
			lineNumber > 0 ? QString::number(lineNumber) : QStringLiteral("."));
		lineNumber = 0;
	}
	if (lineNumber > 0)
		tag += QString::number(lineNumber) + QStringLiteral("</td>");
	else
		tag += QStringLiteral("</td>");
	return tag;
}

/** The colors of a common line: none, or with "Highlight syntax" off the
    plain text's (GetLineColors2). */
void commonLineColors(QColor *background, QColor *text)
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr != nullptr && !mgr->GetBool(OPT_SYNTAX_HIGHLIGHT))
	{
		*background = lm::syntaxColor(R::Bkgnd);
		*text = lm::syntaxColor(R::NormalText);
	}
	else
	{
		*background = QColor();
		*text = QColor();
	}
}

QString pageHeader(const QList<QWidget *> &views, const lm::FileReportOptions &options)
{
	bool text = false;
	bool table = false;
	bool image = false;
	for (const QWidget *view : views)
	{
		const lm::ReportDocType type = lm::reportDocType(view);
		text = text || type == lm::ReportDocType::Text;
		table = table || type == lm::ReportDocType::Table;
		image = image || type == lm::ReportDocType::Image;
	}
	const bool dark = options.darkMode;
	const QString bg = dark ? QStringLiteral("#1e1e1e") : QStringLiteral("#ffffff");
	const QString fg = dark ? QStringLiteral("#e0e0e0") : QStringLiteral("#1a1a1a");
	const QString border = dark ? QStringLiteral("#555555") : QStringLiteral("#a0a0a0");
	const QString titleBg = dark ? QStringLiteral("#2f2f36") : QStringLiteral("#191970");
	const QString titleFg = QStringLiteral("#ffffff");
	const QString tocBg = dark ? QStringLiteral("#2a2f36") : QStringLiteral("#f0f4f8");
	const QString tocBorder = dark ? QStringLiteral("#3a4048") : QStringLiteral("#d0dae3");
	const QString link = dark ? QStringLiteral("#7fb2f0") : QStringLiteral("#0353a4");
	const QString fabBg = dark ? QStringLiteral("#1f4e79") : QStringLiteral("#003366");
	const QString fabFg = QStringLiteral("#ffffff");
	const QString sectionBorder = dark ? QStringLiteral("#3a3a3a") : QStringLiteral("#d0d0d0");
	const QString collapsed = dark ? QStringLiteral("#ffffff") : QStringLiteral("#000000");
	const QString shadow = dark ? QStringLiteral("rgba(0, 0, 0, 0.6)") : QStringLiteral("rgba(0, 0, 0, 0.3)");

	// LibreMerge's name in the title, where upstream's is "WinMerge File
	// Compare Report"
	QString s = QStringLiteral(
		"<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"UTF-8\">\n"
		"<title>LibreMerge File Compare Report</title>\n<style>\n<!--\n");
	s += QStringLiteral("body { font-family: \"Segoe UI\", Arial, sans-serif; margin: 20px; background-color: ")
		+ bg + QStringLiteral("; color: ") + fg + QStringLiteral("; }\n");
	s += QStringLiteral("table { table-layout: fixed; margin: 0; border: none; box-shadow: 0px 0px 3px 1px rgba(0, 0, 0, 0.15); font-size: ")
		+ QString::number(options.fontSize, 'f', 2) + QStringLiteral("pt; }\n");
	s += QStringLiteral(".cmp-table-text td { word-break: break-all; padding: 0 3px; vertical-align: top; }\n");
	s += QStringLiteral(".cmp-table-table td, .cmp-table-table th { word-break: break-all; padding: 0 3px; border: 1px solid ")
		+ border + QStringLiteral("; vertical-align: top; }\n");
	s += QStringLiteral(".cmp-table-image td, .cmp-table-webpage td { border: 1px solid ") + border
		+ QStringLiteral("; }\n");
	s += QStringLiteral(".title { font-weight: 600; color: ") + titleFg
		+ QStringLiteral("; text-align: left; padding: 8px 12px; background-color: ") + titleBg
		+ QStringLiteral("; border-bottom: none; position: sticky; vertical-align: top; text-align: center; top: 0; z-index: 9999; }\n");
	s += QStringLiteral(".title-right, .title-middle { box-shadow: inset 1px 0 ") + bg + QStringLiteral("; }\n");
	s += QStringLiteral(
		".ln { position: sticky; left: 0; }\n"
		".cmp-div-image { overflow: scroll; text-align: center; max-height: calc(100vh - 70px); }\n"
		".cmp-pdf-webpage { width: 100%; height: calc(100vh - 70px) }\n"
		".cmp-table-full { width: 100%; border-collapse: collapse; overflow: hidden; }\n"
		".cmp-table-auto { width: max-content; border-collapse: collapse; overflow: hidden; }\n"
		".cmp-table-header { position: sticky; top: 0; z-index: 99; }\n"
		".cmp-grid { display: grid; grid-template-rows: max-content; height: calc(100vh - 30px); }\n"
		".cmp-grid-2 { grid-template-columns: 50% 50%; }\n"
		".cmp-grid-3 { grid-template-columns: 33.33% 33.33% 33.33%; }\n"
		".cmp-collapsed-row { height: 1px; }\n");
	s += QStringLiteral(".cmp-collapsed-cell { background-color: ") + collapsed + QStringLiteral("; }\n");
	s += QStringLiteral(".cmp-scroll { overflow-x: auto; }\n");
	const bool several = views.size() > 1;
	if (several)
	{
		s += QStringLiteral("#toc { background-color: ") + tocBg + QStringLiteral("; border: 1px solid ")
			+ tocBorder + QStringLiteral("; border-radius: 6px; padding: 12px 20px; margin: 0 0 24px 0; }\n");
		s += QStringLiteral("#toc ol { margin: 0; padding-left: 20px; }\n");
		s += QStringLiteral("#toc a { color: ") + link + QStringLiteral("; text-decoration: none; }\n");
		s += QStringLiteral("#toc a:hover { text-decoration: underline; }\n");
		s += QStringLiteral("#toc-sentinel { height: 1px; }\n");
		s += QStringLiteral("#toc-fab { display: none; position: fixed; top: 48px; left: 20px; z-index: 10000; width: 40px; height: 40px; border-radius: 50%; background-color: ")
			+ fabBg + QStringLiteral("; color: ") + fabFg
			+ QStringLiteral("; border: none; box-shadow: 0 2px 6px ") + shadow
			+ QStringLiteral("; cursor: pointer; font-size: 18px; line-height: 40px; padding: 0; }\n");
		s += QStringLiteral("#toc-fab.visible { display: block; }\n");
		s += QStringLiteral("#toc-fab-panel { display: none; position: fixed; top: 102px; left: 20px; z-index: 10000; background-color: ")
			+ tocBg + QStringLiteral("; border: 1px solid ") + tocBorder
			+ QStringLiteral("; border-radius: 6px; padding: 12px 20px; max-height: 60vh; overflow-y: auto; box-shadow: 0 2px 6px ")
			+ shadow + QStringLiteral("; }\n");
		s += QStringLiteral("#toc-fab-panel.open { display: block; }\n");
		s += QStringLiteral("#toc-fab-panel ol { margin: 0; padding-left: 20px; }\n");
		s += QStringLiteral("#toc-fab-panel a { color: ") + link + QStringLiteral("; text-decoration: none; }\n");
		s += QStringLiteral("#toc-fab-panel a:hover { text-decoration: underline; }\n");
		s += QStringLiteral(".report-section { margin: 0 0 32px 0; padding-bottom: 24px; border-bottom: 1px solid ")
			+ sectionBorder + QStringLiteral("; }\n");
		s += QStringLiteral(".report-section:last-of-type { margin-bottom: 0; padding-bottom: 0; border-bottom: none; }\n");
	}
	if (text || table)
		s += R::htmlStyles();
	s += QStringLiteral("--></style>\n");
	if (table || image)
		s += QString::fromUtf8(R"(<script>
<!--
document.addEventListener("DOMContentLoaded", () => {
	const syncing = new WeakSet();
	document.querySelectorAll("[data-group]").forEach(elem => {
		elem.addEventListener("scroll", () => {
			if (syncing.has(elem))
				return;
			const group = elem.dataset.group;
			document.querySelectorAll(`[data-group="${group}"]`).forEach(other => {
				if (other === elem)
					return;
				syncing.add(other);
				other.scrollTop = elem.scrollTop;
				other.scrollLeft = elem.scrollLeft;
				requestAnimationFrame(() => syncing.delete(other));
			});
		});
	});
});
-->
</script>
)");
	if (several)
		s += QString::fromUtf8(R"(<script>
<!--
document.addEventListener("DOMContentLoaded", function () {
	var isIE = /*@cc_on!@*/false || !!document.documentMode;
	if (isIE) {
		["toc", "toc-fab", "toc-fab-panel"].forEach(function (id) {
			var e = document.getElementById(id);
			if (e) e.style.display = "none";
		});
		return;
	}

	var list = document.getElementById("toc-list");

	Array.prototype.forEach.call(
		document.querySelectorAll("section.report-section"),
		function (section, i) {
			var titles = [];
			Array.prototype.forEach.call(
				section.querySelectorAll(".title"),
				function (elem) {
					var text = elem.textContent.trim();
					if (text.length)
						titles.push(text);
				});
			var label = titles.length ? titles.join(" - ") : "Comparison " + (i + 1);
			var li = document.createElement("li");
			var a = document.createElement("a");
			a.href = "#" + section.id;
			a.textContent = label;
			li.appendChild(a);
			list.appendChild(li);
		});

	var sentinel = document.getElementById("toc-sentinel");
	var fab = document.getElementById("toc-fab");
	var fabPanel = document.getElementById("toc-fab-panel");

	fabPanel.appendChild(list.cloneNode(true));

	var titleElem = document.querySelector(".title");
	if (titleElem) {
		function setTitleHeight() {
			document.documentElement.style.setProperty(
				"--title-height",
				titleElem.getBoundingClientRect().height + "px");
		}
		setTitleHeight();
		window.addEventListener("resize", setTitleHeight);
	}

	if (window.IntersectionObserver) {
		new IntersectionObserver(function (entries) {
			var entry = entries[0];
			fab.classList.toggle("visible", !entry.isIntersecting);
			if (entry.isIntersecting)
				fabPanel.classList.remove("open");
		}, { threshold: 0 }).observe(sentinel);
	}

	fab.addEventListener("click", function () {
		fabPanel.classList.toggle("open");
	});

	fabPanel.addEventListener("click", function (e) {
		if (e.target.tagName === "A")
			fabPanel.classList.remove("open");
	});
});
-->
</script>
)");
	s += QStringLiteral("</head><body>\n");
	if (several)
		s += QStringLiteral(
			"<div id=\"toc-sentinel\"></div>\n"
			"<nav id=\"toc\">\n"
			"<ol id=\"toc-list\"></ol>\n"
			"</nav>\n"
			"<button id=\"toc-fab\" type=\"button\" aria-label=\"Show table of contents\">&#9776;</button>\n"
			"<div id=\"toc-fab-panel\"></div>\n");
	return s;
}

bool documentReport(QWidget *view, lm::ReportContext &context)
{
	if (auto *text = qobject_cast<FileCompareView *>(view))
		return text->generateReport(context);
	if (auto *table = qobject_cast<TableCompareView *>(view))
		return table->generateReport(context);
	if (auto *image = qobject_cast<ImageCompareView *>(view))
		return image->generateReport(context);
	// CHexMergeDoc::GenerateReport: nothing written
	return qobject_cast<HexCompareView *>(view) != nullptr;
}

} // namespace

namespace lm
{

namespace report
{

TextBlocks mergeTextBlocks(const TextBlocks &blocks1, const TextBlocks &blocks2)
{
	const size_t n1 = blocks1.size();
	const size_t n2 = blocks2.size();
	TextBlocks merged(n1 + n2);
	size_t i = 0;
	size_t j = 0;
	size_t k = 0;
	// blocks2[j - 1] where upstream reads before the first: no colors
	const auto previous2 = [&blocks2](size_t at) {
		return at > 0 ? blocks2[at - 1] : TextBlock{ 0, None, None };
	};
	for (;; ++k)
	{
		if (i >= n1 && j >= n2)
			break;
		if (i < n1 && j < n2 && blocks1[i].pos == blocks2[j].pos)
		{
			merged[k].pos = blocks2[j].pos;
			merged[k].color = (blocks2[j].color & ~kColorMask) == None
				? blocks1[i].color | (blocks2[j].color & kColorMask) : blocks2[j].color;
			merged[k].bgColor = blocks2[j].bgColor == None ? blocks1[i].bgColor : blocks2[j].bgColor;
			++i;
			++j;
		}
		else if (j >= n2 || (i < n1 && blocks1[i].pos < blocks2[j].pos))
		{
			const TextBlock before = previous2(j);
			merged[k].pos = blocks1[i].pos;
			if (n2 == 0 || (before.color & ~kColorMask) == None)
				merged[k].color = blocks1[i].color | (n2 == 0 ? 0 : (before.color & kColorMask));
			else
				merged[k].color = before.color;
			merged[k].bgColor = n2 == 0 || before.bgColor == None ? blocks1[i].bgColor : before.bgColor;
			++i;
		}
		else
		{
			merged[k].pos = blocks2[j].pos;
			if (i > 0 && (blocks2[j].color & ~kColorMask) == None)
				merged[k].color = blocks1[i - 1].color | (blocks2[j].color & kColorMask);
			else
				merged[k].color = blocks2[j].color;
			merged[k].bgColor = i > 0 && blocks2[j].bgColor == None
				? blocks1[i - 1].bgColor : blocks2[j].bgColor;
			++j;
		}
	}
	size_t kept = 0;
	for (i = 0; i < k; ++i)
	{
		if (i == 0 || merged[i - 1].color != merged[i].color
			|| merged[i - 1].bgColor != merged[i].bgColor)
			merged[kept++] = merged[i];
	}
	merged.resize(kept);
	return merged;
}

TextBlocks whitespaceTextBlocks(const QString &line, int lineLength)
{
	TextBlocks blocks{ TextBlock{ 0, None, None } };
	for (int i = 0; i < lineLength; ++i)
	{
		const QChar c = line.at(i);
		if (c == QLatin1Char(' ') || c == QLatin1Char('\t'))
		{
			blocks.push_back(TextBlock{ i, None | kIntermediateColor, None });
			while (i < lineLength && (line.at(i) == QLatin1Char(' ') || line.at(i) == QLatin1Char('\t')))
				++i;
			if (i < lineLength)
				blocks.push_back(TextBlock{ i, None, None });
		}
	}
	// the slot after the last is always empty there, so the line's end
	// always gets its block (the line ending's glyph)
	blocks.push_back(TextBlock{ lineLength, None | kIntermediateColor, None });
	return blocks;
}

QString entitiesOf(const QString &text)
{
	return entities(text);
}

QString urlEncodedFileName(const QString &name)
{
	return urlEncodeFileName(name);
}

QString reportPaneTitle(const QString &description, const QString &path)
{
	return paneTitle(description, path);
}

QString reportTitleClass(int pane, int paneCount)
{
	return titleClass(pane, paneCount);
}

QColor intermediateColor(const QColor &a, const QColor &b, float ratio)
{
	const QColor x = rgbOf(a);
	const QColor y = rgbOf(b);
	const auto mix = [ratio](int p, int q) {
		return static_cast<uint8_t>(static_cast<int8_t>((p - q) * ratio) + q);
	};
	return QColor(mix(x.red(), y.red()), mix(x.green(), y.green()), mix(x.blue(), y.blue()));
}

QColor colorOf(int colorIndex)
{
	const DiffColors &C = diffColors();
	const int index = colorIndex & ~kColorMask;
	switch (index)
	{
	case HighlightBkgnd1: return C.selWordDiff;
	case HighlightText1: return C.selWordDiffText;
	case HighlightBkgnd2: return C.wordDiff;
	case HighlightText2: return C.wordDiffText;
	case HighlightBkgnd3: return C.wordDiffDeleted;
	case HighlightBkgnd4: return C.selWordDiffDeleted;
	default: break;
	}
	if (index >= MarkerBkgnd0 && index <= MarkerBkgnd0 + 4)
		return markerColor(index - MarkerBkgnd0);
	return syntaxColor(index);
}

QString htmlStyles()
{
	static const int colors[] = { 3, 6, 7, 8, 9, 10, 11, 12, 13, 15, 17, 20, 21 };
	static const int backgrounds[] = { 2, 5, 14, 16, 18, 19 };
	QString styles;
	for (int i = 0; i < 2; ++i)
	{
		for (const int f : colors)
		{
			for (const int b : backgrounds)
			{
				styles += QStringLiteral(".sf%1b%2%3 {").arg(f).arg(b)
					.arg(i == 0 ? QString() : QStringLiteral("i"));
				QColor color = colorOf(f);
				if (i == 1)
					color = intermediateColor(color, colorOf(b), 0.333f);
				styles += QStringLiteral("color: ") + hex(color) + QStringLiteral("; ");
				styles += QStringLiteral("background-color: ") + hex(colorOf(b)) + QStringLiteral("; ");
				if (syntaxBold(f))
					styles += QStringLiteral("font-weight: bold; ");
				styles += QStringLiteral("}\n");
			}
		}
	}
	const QString margin = hex(colorOf(SelMargin));
	const QString normal = hex(colorOf(NormalText));
	styles += QStringLiteral(".cn {text-align: center; word-break: normal; color: %1; background-color: %2;}\n"
		".ln {text-align: right; word-break: normal; color: %1; background-color: %2;}\n")
		.arg(normal, margin);
	if (diffColors().deletedLineStyle == 1)
	{
		const QColor text = rgbOf(colorOf(NormalText));
		const QString rgba = QStringLiteral("rgba(%1, %2, %3, 0.10)")
			.arg(text.red()).arg(text.green()).arg(text.blue());
		styles += QStringLiteral("td.gl { background-image: repeating-linear-gradient(-45deg, "
			"transparent 0px, transparent calc(0.4714em - 2px), %1 calc(0.4714em - 2px), "
			"%1 0.4714em); }\n").arg(rgba);
	}
	return styles;
}

QString htmlAttribute(int colorIndex, int bgColorIndex, const QColor &text, const QColor &background,
	bool ghostLine)
{
	const bool forceText = !text.isValid() || (colorIndex & kApplyForce) != 0;
	const bool forceBack = !background.isValid() || (bgColorIndex & kApplyForce) != 0;
	if (forceText && forceBack)
		return QStringLiteral("class=\"sf%1b%2%3\"").arg(colorIndex & ~kColorMask)
			.arg(bgColorIndex & ~kColorMask)
			.arg((colorIndex & kIntermediateColor) ? QStringLiteral("i") : QString());
	QColor color = forceText ? colorOf(colorIndex) : text;
	const QColor back = forceBack ? colorOf(bgColorIndex) : background;
	if (colorIndex & kIntermediateColor)
		color = intermediateColor(color, back, 0.333f);
	QString attribute = QStringLiteral("style=\"color: ") + hex(color) + QStringLiteral("; ");
	attribute += QStringLiteral("background-color: ") + hex(back) + QStringLiteral("; ");
	if (syntaxBold(colorIndex & ~kColorMask))
		attribute += QStringLiteral("font-weight: bold; ");
	attribute += QStringLiteral("\"");
	if (ghostLine)
		attribute += QStringLiteral(" class=\"gl\"");
	return attribute;
}

QString columnName(int column)
{
	QString name;
	for (int i = 0;; ++i)
	{
		name.prepend(QChar(static_cast<char16_t>('A' + (column % 26) - (i == 0 ? 0 : 1))));
		column /= 26;
		if (column == 0)
			break;
	}
	return name;
}

QString escapeHtml(const QString &text, bool *lastCharSpace, int *nonbreakChars)
{
	QString out;
	for (int i = 0; i < text.size(); ++i)
	{
		const QChar ch = text.at(i);
		switch (ch.unicode())
		{
		case '&':
			out += QStringLiteral("&amp;");
			*lastCharSpace = false;
			++*nonbreakChars;
			break;
		case '<':
			out += QStringLiteral("&lt;");
			*lastCharSpace = false;
			++*nonbreakChars;
			break;
		case '>':
			out += QStringLiteral("&gt;");
			*lastCharSpace = false;
			++*nonbreakChars;
			break;
		case 0xB7:
		case 0xBB:
			out += ch;
			out += QStringLiteral("<wbr>");
			*lastCharSpace = false;
			*nonbreakChars = 0;
			break;
		case ' ':
			if (i == 0 || *lastCharSpace)
			{
				out += QStringLiteral("&nbsp;");
				*lastCharSpace = false;
			}
			else
			{
				out += QLatin1Char(' ');
				*lastCharSpace = true;
			}
			*nonbreakChars = 0;
			break;
		default:
			out += ch;
			*lastCharSpace = false;
			++*nonbreakChars;
			break;
		}
		if (*nonbreakChars % kNonbreakLimit == kNonbreakLimit - 1)
		{
			out += QStringLiteral("<wbr>");
			*nonbreakChars = 0;
		}
	}
	return out;
}

QString htmlLine(const HtmlLine &line, const QString &tag)
{
	const TextBlocks &blocks = line.blocks;
	bool lastCharSpace = false;
	int nonbreakChars = 0;
	QString html;
	if (line.table)
	{
		int column = 0;
		bool inQuote = false;
		html += cellOpen(line, tag, column);
		for (size_t j = 0; j < blocks.size(); ++j)
		{
			int blockBegin = blocks[j].pos;
			const int blockEnd = j + 1 < blocks.size() ? blocks[j + 1].pos : line.length;
			for (int i = blockBegin; i < blockEnd && i < line.chars.size(); ++i)
			{
				const QChar c = line.chars.at(i);
				if (!inQuote && c == line.delimiter)
				{
					html += makeSpan(blocks[j], expandChars(line, blockBegin, i + 1 - blockBegin),
						line, &lastCharSpace, &nonbreakChars);
					blockBegin = i + 1;
					lastCharSpace = false;
					nonbreakChars = 0;
					++column;
					html += QStringLiteral("</code></") + tag + QStringLiteral(">")
						+ cellOpen(line, tag, column);
				}
				else if (c == line.quote)
					inQuote = !inQuote;
			}
			html += makeSpan(blocks[j], expandChars(line, blockBegin, blockEnd - blockBegin),
				line, &lastCharSpace, &nonbreakChars);
		}
		return html + QStringLiteral("</code></") + tag + QStringLiteral(">");
	}
	html += QLatin1Char('<') + tag + QLatin1Char(' ')
		+ htmlAttribute(NormalText, Bkgnd, line.text, line.background, line.ghost)
		+ QStringLiteral("><code>");
	size_t i = 0;
	for (; i + 1 < blocks.size(); ++i)
	{
		const QString expanded = expandChars(line, blocks[i].pos, blocks[i + 1].pos - blocks[i].pos);
		if (!expanded.isEmpty())
			html += makeSpan(blocks[i], expanded, line, &lastCharSpace, &nonbreakChars);
	}
	if (!blocks.empty())
	{
		const QString expanded = expandChars(line, blocks[i].pos, line.length - blocks[i].pos);
		if (!expanded.isEmpty())
			html += makeSpan(blocks[i], expanded, line, &lastCharSpace, &nonbreakChars);
		if (expanded == QString(expanded.size(), QLatin1Char(' ')))
			html += QStringLiteral("&nbsp;");
	}
	return html + QStringLiteral("</code></") + tag + QStringLiteral(">");
}

} // namespace report

FileReportOptions fileReportOptions()
{
	FileReportOptions options;
	COptionsMgr *mgr = GetOptionsMgr();
	options.includeAllImagePages = mgr == nullptr || mgr->GetBool(OPT_REPORTFILES_INCLUDEALLIMAGEPAGES);
	options.darkMode = Theme::instance()->dark();
	// the compare font, not its zoom (LibreMerge's is the system's)
	const double size = QFontDatabase::systemFont(QFontDatabase::FixedFont).pointSizeF();
	options.fontSize = size > 0 ? size : 10.0;
	return options;
}

ReportDocType reportDocType(const QWidget *view)
{
	if (qobject_cast<const FileCompareView *>(view) != nullptr)
		return ReportDocType::Text;
	if (qobject_cast<const TableCompareView *>(view) != nullptr)
		return ReportDocType::Table;
	if (qobject_cast<const ImageCompareView *>(view) != nullptr)
		return ReportDocType::Image;
	if (qobject_cast<const HexCompareView *>(view) != nullptr)
		return ReportDocType::Binary;
	return ReportDocType::Unknown;
}

QString reportItemTitle(const QWidget *view)
{
	if (auto *text = qobject_cast<const FileCompareView *>(view))
		return text->tabTitle();
	if (auto *table = qobject_cast<const TableCompareView *>(view))
		return table->tabTitle();
	if (auto *image = qobject_cast<const ImageCompareView *>(view))
		return image->tabTitle();
	if (auto *hex = qobject_cast<const HexCompareView *>(view))
		return hex->tabTitle();
	return QString();
}

DiffImage reportItemImage(const QWidget *view)
{
	if (auto *text = qobject_cast<const FileCompareView *>(view))
		return text->diffCount() == 0 ? DiffImage::TextSame : DiffImage::TextDiff;
	if (auto *table = qobject_cast<const TableCompareView *>(view))
		return table->diffCount() == 0 ? DiffImage::TextSame : DiffImage::TextDiff;
	if (auto *image = qobject_cast<const ImageCompareView *>(view))
		return image->diffCount() == 0 ? DiffImage::ImageSame : DiffImage::ImageDiff;
	if (auto *hex = qobject_cast<const HexCompareView *>(view))
		return hex->diffCount() == 0 ? DiffImage::BinSame : DiffImage::BinDiff;
	return DiffImage::TextDiff;
}

bool writeFileReport(const QList<QWidget *> &views, const QString &path,
	const FileReportOptions &options, QString *error)
{
	if (views.isEmpty())
		return false;
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
	{
		*error = QCoreApplication::translate("FileReport", "Error creating the report:\n%1")
			.arg(file.errorString());
		return false;
	}
	// paths::RemoveExtension + ".files"
	const QFileInfo info(path);
	const QString name = info.fileName();
	const int dot = name.lastIndexOf(QLatin1Char('.'));
	QString page = pageHeader(views, options);
	ReportContext context;
	context.out = &page;
	context.includeAllImagePages = options.includeAllImagePages;
	context.outputDirectory = info.path() + QLatin1Char('/')
		+ (dot > 0 ? name.left(dot) : name) + QStringLiteral(".files");
	int index = 0;
	for (QWidget *view : views)
	{
		if (view == nullptr)
			continue;
		context.index = index;
		bool ok = false;
		if (views.size() > 1)
		{
			page += QStringLiteral("<section id=\"doc%1\" class=\"report-section\">\n").arg(index);
			ok = documentReport(view, context);
			page += QStringLiteral("</section>\n");
		}
		else
			ok = documentReport(view, context);
		if (!ok)
		{
			*error = QStringLiteral("Failed to generate report for document %1.").arg(index + 1);
			file.write(page.toUtf8());
			return false;
		}
		++index;
	}
	page += QStringLiteral("</body>\n</html>\n");
	const QByteArray bytes = page.toUtf8();
	if (file.write(bytes) != bytes.size())
	{
		*error = QCoreApplication::translate("FileReport", "Error creating the report:\n%1")
			.arg(file.errorString());
		return false;
	}
	return true;
}

bool copyFileReportToClipboard(const QString &path, QString *error)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
	{
		*error = QCoreApplication::translate("FileReport", "Cannot open file\n%1\n\n%2")
			.arg(QDir::toNativeSeparators(path), file.errorString());
		return false;
	}
	const QString content = QString::fromUtf8(file.readAll());
	auto *data = new QMimeData;
	data->setUrls({ QUrl::fromLocalFile(path) });
	data->setText(content);
	data->setHtml(content);
	QApplication::clipboard()->setMimeData(data);
	return true;
}

FileComparisonKind fileComparisonKind(const QStringList &paths, bool forceText)
{
	const bool pairOrTrio = paths.size() == 2 || paths.size() == 3;
	if (!forceText && pairOrTrio)
	{
		for (const QString &path : paths)
		{
			if (isImageFile(path))
				return FileComparisonKind::Image;
			if (matchesBinaryFilePatterns(path))
				return FileComparisonKind::Binary;
		}
	}
	if (!forceText && pairOrTrio
		&& std::any_of(paths.cbegin(), paths.cend(), [](const QString &path) {
			return tablePropertiesByFileName(path).isTable;
		}))
		return FileComparisonKind::Table;
	if (pairOrTrio && std::any_of(paths.cbegin(), paths.cend(), looksBinary))
		return FileComparisonKind::Binary;
	return FileComparisonKind::Text;
}

std::unique_ptr<QWidget> openReportComparison(const QStringList &paths, QString *error)
{
	const auto open = [&paths, error](auto view) -> std::unique_ptr<QWidget> {
		if (!view->compare(paths, error))
			return nullptr;
		// as one opened in a window (MoveOnLoad)
		if (OptionsDialog::scrollToFirstDiff())
			view->gotoFirstDiff();
		return view;
	};
	switch (fileComparisonKind(paths))
	{
	case FileComparisonKind::Image: return open(std::make_unique<ImageCompareView>());
	case FileComparisonKind::Binary: return open(std::make_unique<HexCompareView>());
	case FileComparisonKind::Table: return open(std::make_unique<TableCompareView>());
	case FileComparisonKind::Text: break;
	}
	return open(std::make_unique<FileCompareView>());
}

} // namespace lm

// --- the comparisons' own parts (IMergeDoc::GenerateReport) ---

bool FileCompareView::generateReport(lm::ReportContext &context)
{
	QString &out = *context.out;
	const int cmpIdx = context.index + 1;
	const int panes = m_paneCount;
	COptionsMgr *mgr = GetOptionsMgr();
	const bool viewTabs = mgr != nullptr && mgr->GetBool(OPT_VIEW_WHITESPACE);
	const bool viewEols = mgr != nullptr && mgr->GetBool(OPT_VIEW_EOL);
	const bool lineDiffs = lm::viewLineDifferences();
	const lm::TextMarkers *markers = lm::TextMarkers::instance();
	const bool marking = markers->enabled() && !markers->markers().empty();
	const lm::DiffColors &C = lm::diffColors();

	QTextDocument *docs[3] = {};
	int lineCount[3] = {};
	std::vector<int> blockOf[3];
	QHash<int, QList<const WordSpan *>> spansOf[3];
	for (int p = 0; p < panes; ++p)
	{
		docs[p] = m_panes[p]->document();
		lineCount[p] = docs[p]->blockCount();
		blockOf[p].assign(lineCount[p], -1);
		for (size_t b = 0; b < m_blocks.size(); ++b)
			for (int v = std::max(0, m_blocks[b].viewBegin);
				v <= m_blocks[b].viewEnd && v < lineCount[p]; ++v)
				blockOf[p][v] = static_cast<int>(b);
	}
	for (const WordSpan &span : m_wordSpans)
		if (span.side >= 0 && span.side < panes)
			spansOf[span.side][span.line].append(&span);

	const auto ghostAt = [&](int p, int v) {
		return isGhostBlock(docs[p]->findBlockByNumber(v)) || m_lineNumbers[p].value(v, -1) < 0;
	};
	// LF_DIFF and LF_GHOST: the lines a difference's anchor goes by
	const auto diffOrGhost = [&](int p, int v) {
		if (ghostAt(p, v))
			return true;
		const int b = blockOf[p][v];
		return b >= 0 && !m_blocks[b].trivial && !m_blocks[b].resolved;
	};
	const auto visible = [this](int v) { return !m_hiddenLines.value(v, false); };

	// one view line of a pane, as GetHTMLLine has it
	const auto lineHtml = [&](int p, int v) {
		const QTextBlock textBlock = docs[p]->findBlockByNumber(v);
		const bool ghost = ghostAt(p, v);
		lm::report::HtmlLine line;
		line.ghost = ghost;
		line.chars = textBlock.text();
		line.textLength = static_cast<int>(line.chars.size());
		line.length = line.textLength;
		line.tabSize = lm::tabSize();
		line.viewTabs = viewTabs;
		line.viewEols = viewEols;
		if (viewEols)
		{
			line.eolGlyph = eolGlyph(p, textBlock);
			if (!line.eolGlyph.isEmpty())
			{
				line.chars += QLatin1Char('\n');
				++line.length;
			}
		}
		// GetLineColors2
		const int b = blockOf[p][v];
		bool colored = false;
		if (b >= 0)
			colored = diffLineColors(static_cast<size_t>(b), p, v - m_blocks[b].viewBegin,
				&line.background, &line.text);
		if (!colored)
			commonLineColors(&line.background, &line.text);

		// ParseLine: the syntax's colors, or the plain text's
		lm::report::TextBlocks parsed;
		if (m_highlighters[p] != nullptr)
			for (const LangServices::TEXTBLOCK &block : m_highlighters[p]->lineBlocks(textBlock))
				parsed.push_back({ block.m_nCharPos, block.m_nColorIndex, block.m_nBgColorIndex });
		if (parsed.empty())
			parsed.push_back({ 0, lm::report::NormalText, lm::report::Bkgnd });

		// GetAdditionalTextBlocks: the differences inside a different line
		lm::report::TextBlocks additional;
		if (b >= 0 && !ghost && lineDiffs && !m_diffStale)
		{
			const Block &block = m_blocks[b];
			const int real = m_lineNumbers[p].value(v, 0) - 1;
			const bool snp = panes == 3 && !block.trivial
				&& ((p == 0 && block.op == OP_3RDONLY) || (p == 2 && block.op == OP_1STONLY));
			int unempty = 0;
			for (int s = 0; s < panes; ++s)
				unempty += block.end[s] >= block.begin[s] ? 1 : 0;
			if (!block.trivial && !block.resolved && !snp && !m_movedLines[p].contains(real)
				&& unempty >= 2)
			{
				const bool current = b == m_current;
				QList<const WordSpan *> spans = spansOf[p].value(real);
				std::sort(spans.begin(), spans.end(), [](const WordSpan *x, const WordSpan *y) {
					return x->start < y->start;
				});
				additional.push_back({ 0, lm::report::None, lm::report::None });
				const QColor wordText = current ? C.selWordDiffText : C.wordDiffText;
				for (const WordSpan *span : spans)
				{
					const bool deleted = span->oneSided || span->length == 0;
					const int color = lm::report::kApplyForce | (wordText.isValid()
						? (current ? lm::report::HighlightText1 : lm::report::HighlightText2)
						: lm::report::None);
					const int bg = lm::report::kApplyForce | (current
						? (deleted ? lm::report::HighlightBkgnd4 : lm::report::HighlightBkgnd1)
						: (deleted ? lm::report::HighlightBkgnd3 : lm::report::HighlightBkgnd2));
					additional.push_back({ span->start, color, bg });
					additional.push_back({ span->start + span->length, lm::report::None,
						lm::report::None });
				}
			}
		}
		lm::report::TextBlocks merged = additional;
		if (marking)
		{
			// GetMarkerTextBlocks
			const QTextDocument *doc = docs[p];
			QList<lm::TextMarkers::Stretch> stretches = markers->stretches(v, lineCount[p],
				[doc](int l) { return doc->findBlockByNumber(l).text(); },
				[this, p, doc](int l) { return markerEol(p, doc->findBlockByNumber(l)); });
			if (!stretches.isEmpty())
			{
				std::sort(stretches.begin(), stretches.end(),
					[](const auto &x, const auto &y) { return x.start < y.start; });
				lm::report::TextBlocks marked{ { 0, lm::report::None, lm::report::None } };
				for (const auto &stretch : stretches)
				{
					marked.push_back({ stretch.start, lm::report::None,
						(lm::report::MarkerBkgnd0 + stretch.color) | lm::report::kApplyForce });
					marked.push_back({ stretch.start + stretch.length, lm::report::None,
						lm::report::None });
				}
				merged = lm::report::mergeTextBlocks(additional,
					lm::report::mergeTextBlocks({}, marked));
			}
		}
		line.blocks = lm::report::mergeTextBlocks(parsed, merged);
		if (viewTabs || viewEols)
			line.blocks = lm::report::mergeTextBlocks(line.blocks,
				lm::report::whitespaceTextBlocks(line.chars, line.textLength));
		return lm::report::htmlLine(line, QStringLiteral("td"));
	};

	out += QStringLiteral("<table class=\"cmp-table-text cmp-table-full cmp-table-%1\">\n<colgroup>\n").arg(panes);
	// the line numbers' column, as wide as the first pane's count needs
	// (they always show here)
	const double margin = QString::number(lineCount[0]).size() / 1.5 + 0.5;
	for (int p = 0; p < panes; ++p)
		out += QStringLiteral("<col style=\"width: %1em;\" />\n<col style=\"width: calc(100% / %2 - %1em);\" />\n")
			.arg(QString::number(margin, 'f', 1)).arg(panes);
	out += QStringLiteral("</colgroup>\n<thead>\n<tr>\n");
	for (int p = 0; p < panes; ++p)
	{
		const QString caption = sideCaption(p);
		out += QStringLiteral("<th colspan=\"2\" class=\"title %1\">").arg(titleClass(p, panes));
		out += entities(paneTitle(caption, m_sides[p].path));
		out += QStringLiteral("</th>\n");
	}
	out += QStringLiteral("</tr>\n</thead>\n<tbody>\n");

	int idx[3] = {};
	int nDiff = 0;
	for (;;)
	{
		out += QStringLiteral("<tr>\n");
		for (int p = 0; p < panes; ++p)
		{
			while (idx[p] < lineCount[p] && !visible(idx[p]))
				++idx[p];
			if (idx[p] < lineCount[p])
			{
				const int v = idx[p];
				const bool startsDiff = diffOrGhost(p, v) && (v == 0 || !diffOrGhost(p, v - 1));
				const int number = ghostAt(p, v) ? 0 : m_lineNumbers[p].value(v, 0);
				out += lineNumberCell(p, startsDiff, number, cmpIdx, &nDiff);
				out += lineHtml(p, v);
				++idx[p];
			}
			else
				out += QStringLiteral("<td class=\"ln\"></td><td></td>");
			out += QLatin1Char('\n');
		}
		out += QStringLiteral("</tr>\n");

		bool borderLine = false;
		for (int p = 0; p < panes; ++p)
			borderLine = borderLine || (idx[p] < lineCount[p] && !visible(idx[p]));
		if (borderLine)
		{
			out += QStringLiteral("<tr class=\"cmp-collapsed-row\">");
			for (int p = 0; p < panes; ++p)
				out += idx[p] < lineCount[p] && !visible(idx[p])
					? QStringLiteral("<td colspan=\"2\" class=\"cmp-collapsed-cell\"></td>")
					: QStringLiteral("<td colspan=\"2\"></td>");
			out += QStringLiteral("</tr>\n");
		}
		bool done = true;
		for (int p = 0; p < panes; ++p)
			done = done && idx[p] >= lineCount[p];
		if (done)
			break;
	}
	out += QStringLiteral("</tbody>\n</table>\n");
	return true;
}

bool TableCompareView::generateReport(lm::ReportContext &context)
{
	QString &out = *context.out;
	const int cmpIdx = context.index + 1;
	const int panes = m_paneCount;
	const bool lineDiffs = lm::viewLineDifferences();
	const lm::DiffColors &C = lm::diffColors();
	const auto visible = [this](int v) { return !m_hiddenRows.value(v, false); };

	out += QStringLiteral("<div class=\"cmp-grid cmp-grid-%1\">\n").arg(panes);
	for (int p = 0; p < panes; ++p)
		out += QStringLiteral("<div class=\"title %1\">").arg(titleClass(p, panes))
			+ entities(paneTitle(m_descriptions[p], m_sides[p].path)) + QStringLiteral("</div>\n");

	for (int p = 0; p < panes; ++p)
	{
		const Side &side = m_sides[p];
		const QChar delimiter = side.props.delimiter;
		const QChar quote = side.props.quote;
		const int lineCount = static_cast<int>(m_viewToReal[p].size());
		std::vector<int> blockOf(lineCount, -1);
		for (size_t b = 0; b < m_blocks.size(); ++b)
			for (int v = std::max(0, m_blocks[b].viewBegin); v <= m_blocks[b].viewEnd && v < lineCount; ++v)
				blockOf[v] = static_cast<int>(b);
		const auto rawLine = [&side](int real) {
			return real >= 0 && real < side.rawLines.size() ? side.rawLines.at(real) : QString();
		};
		int columnCountMax = 1;
		for (int v = 0; v < lineCount; ++v)
			columnCountMax = std::max(columnCountMax,
				static_cast<int>(fieldRanges(rawLine(m_viewToReal[p].at(v)), delimiter, quote).size()));
		const auto diffOrGhost = [&](int v) {
			const int real = m_viewToReal[p].at(v);
			return real < 0 || (blockOf[v] >= 0 && !m_blocks[blockOf[v]].trivial);
		};

		out += QStringLiteral("<div data-group=\"%1\" class=\"cmp-scroll\">\n"
			"<table class=\"cmp-table-table cmp-table-auto\">\n").arg(cmpIdx);
		out += QStringLiteral("<tr class=\"cmp-table-header\">");
		QString header = QStringLiteral("<th class=\"cn\"></th>");
		for (int column = 0; column < columnCountMax; ++column)
			header += QStringLiteral("<th class=\"cn\">") + lm::report::columnName(column) + QStringLiteral("</th>");
		out += header + QStringLiteral("</tr>");
		int nDiff = 0;
		for (int v = 0; v < lineCount; ++v)
		{
			if (!visible(v))
				continue;
			const int real = m_viewToReal[p].at(v);
			const int b = blockOf[v];
			// no Wrap Lines here: one row each (GetSubLines)
			out += QStringLiteral("<tr style=\"height: %1em\">").arg(QString::number(1 * 1.2 + 0.1, 'f', 1));
			const bool startsDiff = diffOrGhost(v) && (v == 0 || !diffOrGhost(v - 1));
			out += lineNumberCell(p, startsDiff, real >= 0 ? real + 1 : 0, cmpIdx, &nDiff);

			lm::report::HtmlLine line;
			line.table = true;
			line.ghost = real < 0;
			line.chars = rawLine(real);
			line.textLength = line.length = static_cast<int>(line.chars.size());
			line.delimiter = delimiter;
			line.quote = quote;
			const auto fields = fieldRanges(line.chars, delimiter, quote);
			line.columnCount = static_cast<int>(fields.size());
			line.columnCountMax = columnCountMax;
			// the rows' colors as the grid has them
			bool current = false;
			if (real < 0)
			{
				line.background = C.diffDeleted;
				line.text = C.diffText;
			}
			else if (b >= 0 && m_blocks[b].trivial)
			{
				line.background = C.trivial;
				line.text = C.trivialText;
			}
			else if (b >= 0)
			{
				current = b == m_current;
				line.background = current ? C.selDiff : C.diff;
				line.text = current ? C.selDiffText : C.diffText;
			}
			else
				commonLineColors(&line.background, &line.text);
			// the cells that differ, as the differences inside the line,
			// in the colors the grid gives them
			lm::report::TextBlocks additional;
			if (real >= 0 && b >= 0 && !m_blocks[b].trivial && lineDiffs)
			{
				additional.push_back({ 0, lm::report::None, lm::report::None });
				const QColor wordText = current ? C.selWordDiffText : C.wordDiffText;
				for (int column = 0; column < line.columnCount; ++column)
				{
					if (!m_cellDiffs[p].contains(tableCellKey(real, column)))
						continue;
					const int color = lm::report::kApplyForce | (wordText.isValid()
						? (current ? lm::report::HighlightText1 : lm::report::HighlightText2)
						: lm::report::None);
					const int bg = lm::report::kApplyForce
						| (current ? lm::report::HighlightBkgnd4 : lm::report::HighlightBkgnd3);
					additional.push_back({ fields[column].first, color, bg });
					additional.push_back({ fields[column].second, lm::report::None, lm::report::None });
				}
			}
			line.blocks = lm::report::mergeTextBlocks(
				{ { 0, lm::report::NormalText, lm::report::Bkgnd } }, additional);
			out += lm::report::htmlLine(line, QStringLiteral("td"));
			out += QStringLiteral("\n</tr>\n");
			if (v + 1 < lineCount && !visible(v + 1))
				out += QStringLiteral("<tr class=\"cmp-collapsed-row\"><td colspan=\"%1\" class=\"cmp-collapsed-cell\"></td></tr>\n")
					.arg(columnCountMax + 1);
		}
		out += QStringLiteral("</table></div>\n");
	}
	out += QStringLiteral("</div>\n");
	return true;
}
