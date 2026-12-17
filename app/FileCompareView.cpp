// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "Translations.h"

#include "FileCompareView.h"
#include "AutoMerge.h"

#include "BinaryFiles.h"
#include "FilepathEdit.h"
#include "NewComparisonView.h"

#include <QAction>
#include <climits>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QLineEdit>
#include <QPushButton>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QRegularExpression>
#include "Dialogs.h"
#include <QScrollBar>
#include <QWheelEvent>
#include <QSettings>
#include <QSplitter>
#include <QStringList>
#include <QTemporaryFile>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>

#include "DiffTextEdit.h"
#include "DisplayFilterBar.h"
#include "EngineOptions.h"
#include "FileFilterCombo.h"
#include "FileFilters.h"
#include "Icons.h"
#include "GoToDialog.h"
#include "PaneSearch.h"
#include "LocationPane.h"
#include "PopupList.h"
#include "SyntaxHighlighter.h"
#include "TextDefinition.h"
#include "FileOps.h"
#include "MessageBoxes.h"
#include "Settings.h"
#include "OptionsDialog.h"
#include "Theme.h"

// engine
#include "DiffWrapper.h"
#include "DiffList.h"
#include "FilterEngine/FilterExpression.h"
#include "FilterEngine/ILineDataProvider.h"
#include "FilterList.h"
#include "LineFilterHelper.h"
#include "LineFiltersList.h"
#include "MovedLines.h"
#include "OptionsDef.h"
#include "OptionsMgr.h"
#include "PathContext.h"
#include "UniFile.h"
#include "charsets.h"
#include "codepage_detect.h"
#include "unicoder.h"
#include "stringdiffs.h"
#include "SubstitutionFiltersList.h"
#include "UnicodeString.h"
#include "SyntaxColors.h"
#include <windows.h> // ports: COLOR_*

namespace
{

// skip intra-line marks for pathologically large blocks
constexpr int kMaxWordDiffBlockBytes = 256 * 1024;

/** Map an inclusive UTF-8 byte range from the engine onto UTF-16 offsets
    of the QString it was encoded from. */
void byteRangeToU16(const QString &line, int beginByte, int endByte,
	int *startU16, int *lengthU16)
{
	int bytePos = 0;
	int start = -1, end = -1;
	const int size = line.size();
	for (int i = 0; i < size;)
	{
		const QChar ch = line.at(i);
		int u16len = 1;
		char32_t cp = ch.unicode();
		if (ch.isHighSurrogate() && i + 1 < size && line.at(i + 1).isLowSurrogate())
		{
			cp = QChar::surrogateToUcs4(ch, line.at(i + 1));
			u16len = 2;
		}
		const int u8len = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
		if (start < 0 && beginByte < bytePos + u8len)
			start = i;
		if (endByte < bytePos + u8len)
		{
			end = i + u16len;
			break;
		}
		bytePos += u8len;
		i += u16len;
	}
	if (start < 0)
		start = size;
	if (end < 0)
		end = size;
	*startU16 = start;
	*lengthU16 = qMax(0, end - start);
}

/** The status bar's encoding (CMergeStatusBar::MergeStatus::SetLineInfo):
    the code page's name in the engine's charset table, and BOM. A Unicode
    file's code page is its form's (FileTextEncoding::SetUnicoding). */
QString encodingName(int unicoding, int codepage, bool bom)
{
	if (unicoding == ucr::UCS2LE)
		codepage = ucr::CP_UCS2LE;
	else if (unicoding == ucr::UCS2BE)
		codepage = ucr::CP_UCS2BE;
	else if (unicoding == ucr::UTF8)
		codepage = ucr::CP_UTF_8;
	const char *name = GetEncodingNameFromCodePage(codepage);
	QString text = name != nullptr ? QString::fromLatin1(name) : QString();
	if (bom)
		text += QStringLiteral(" BOM");
	return text;
}

/** The status bar's line ending, as upstream's EOL pane names it
    (CCrystalTextView::OnUpdateIndicatorCRLF). */
QString eolName(const QString &eol, bool mixed = false)
{
	if (mixed)
		return QCoreApplication::translate("FileCompareView", "Mixed");
	if (eol == QStringLiteral("\r\n"))
		return QStringLiteral("Win");
	if (eol == QStringLiteral("\r"))
		return QStringLiteral("Mac");
	return QStringLiteral("Unix");
}

/** The block property a line of a file of mixed endings keeps its own
    ending in, when it is not the file's. A block format goes with the
    text through undo and redo. */
const int kEolProperty = QTextFormat::UserProperty + 1;
/** The Convert Line Endings it was set after: the format comes back with
    undo, the conversion does not. */
const int kEolConversionProperty = QTextFormat::UserProperty + 2;

/** What a copy with text selected takes in (OPT_COPY_GRANULARITY, as
    CMergeEditView numbers it). */
enum CopyGranularity { DiffHunk, InlineDiff, Line, Character };

/** A UTF-8 byte offset into a line, the engine's, as an offset into the
    line's UTF-16 text: the start of the character it falls in, or its end
    with roundUp. */
int u16Offset(const QString &line, int byteOffset, bool roundUp)
{
	int bytePos = 0;
	const int size = line.size();
	for (int i = 0; i < size;)
	{
		const QChar ch = line.at(i);
		int u16len = 1;
		char32_t cp = ch.unicode();
		if (ch.isHighSurrogate() && i + 1 < size && line.at(i + 1).isLowSurrogate())
		{
			cp = QChar::surrogateToUcs4(ch, line.at(i + 1));
			u16len = 2;
		}
		const int u8len = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
		if (byteOffset < bytePos + u8len)
			return byteOffset > bytePos && roundUp ? i + u16len : i;
		bytePos += u8len;
		i += u16len;
	}
	return size;
}

/** A position in a document as a CEPoint's offset in the line and line. */
std::pair<int, int> viewPointOf(const QTextDocument *doc, int position)
{
	const QTextBlock block = doc->findBlock(position);
	return { position - block.position(), block.blockNumber() };
}

/** The status bar's ending, a click on it opening its menu
    (CMergeEditView::OnStatusBarClick). */
class ClickableLabel : public QLabel
{
public:
	explicit ClickableLabel(QWidget *parent, std::function<void(const QPoint &)> onClick)
		: QLabel(parent)
		, m_onClick(std::move(onClick))
	{
	}

protected:
	void mousePressEvent(QMouseEvent *event) override
	{
		if (event->button() == Qt::LeftButton)
			m_onClick(event->globalPosition().toPoint());
		QLabel::mousePressEvent(event);
	}

private:
	std::function<void(const QPoint &)> m_onClick;
};

/** ShowCannotCopyInvisibleLinesError. */
void showCannotCopyInvisibleLinesError(QWidget *parent)
{
	lm::showError(parent, FileCompareView::tr("Merging/copying differences that contain "
		"hidden lines is not currently supported.\n\nPlease clear the display filter or "
		"adjust the filter settings to show all lines before merging."));
}

} // namespace

/**
 * What a line filter expression asks about the lines (CMergeDoc as an
 * ILineDataProvider): the view lines of every pane, ghost lines included,
 * with the flags upstream's text buffers carry, taken once when the
 * filter is about to look at them all.
 */
class FileCompareView::LineProvider : public ILineDataProvider
{
public:
	explicit LineProvider(const FileCompareView *view)
		: m_view(view)
	{
		const int sides = view->m_paneCount;
		for (int side = 0; side < sides; ++side)
		{
			const QTextDocument *doc = view->m_panes[side]->document();
			m_flags[side].assign(doc->blockCount(), 0);
			m_realIndex[side].assign(doc->blockCount(), 0);
			int line = 0;
			int real = 0;
			for (QTextBlock block = doc->begin(); block.isValid(); block = block.next(), ++line)
			{
				// (a ghost line counts as the real line that follows it,
				// as CDiffTextBuffer::ComputeRealLine has it)
				m_realIndex[side][line] = real;
				if (isGhostBlock(block))
					m_flags[side][line] |= LF_GHOST;
				else
					++real;
			}
			m_realCount[side] = real;
		}
		// the difference flags, as PrimeTextBuffers sets them
		for (const Block &block : view->m_blocks)
		{
			if (block.resolved)
				continue;
			for (int side = 0; side < sides; ++side)
			{
				unsigned threeWay = 0;
				if (block.op == OP_1STONLY)
					threeWay = LF_DIFF_1STONLY;
				else if (block.op == OP_2NDONLY)
					threeWay = LF_DIFF_2NDONLY;
				else if (block.op == OP_3RDONLY)
					threeWay = LF_DIFF_3RDONLY;
				for (int line = block.viewBegin; line <= block.viewEnd
					&& line < static_cast<int>(m_flags[side].size()); ++line)
				{
					unsigned &flags = m_flags[side][line];
					flags |= threeWay;
					if (block.trivial)
						flags |= LF_TRIVIAL;
					else if (!(flags & LF_GHOST))
						flags |= LF_DIFF;
				}
			}
		}
		for (int side = 0; side < sides; ++side)
			for (const int real : view->m_movedLines[side])
				if (real >= 0 && real < static_cast<int>(view->m_realToView[side].size()))
				{
					const int line = view->m_realToView[side][real];
					if (line >= 0 && line < static_cast<int>(m_flags[side].size()))
						m_flags[side][line] |= LF_MOVED;
				}
	}

	int GetLineCount() const override
	{
		return static_cast<int>(m_flags[0].size());
	}
	std::string GetLine(int pane, int lineIndex) const override
	{
		if (!valid(pane, lineIndex))
			return {};
		return m_view->m_panes[pane]->document()->findBlockByNumber(lineIndex)
			.text().toStdString();
	}
	// (no table editing in this view: a line is its one column)
	int GetColumnCount(int, int) const override { return 1; }
	std::string GetColumn(int pane, int lineIndex, int) const override
	{
		return GetLine(pane, lineIndex);
	}
	/** CMergeDoc::GetColumns out of table editing: the line, for any
	    column asked. */
	std::string GetColumns(int pane, int lineIndex, const std::vector<int> &columns) const override
	{
		return columns.empty() ? std::string() : GetLine(pane, lineIndex);
	}
	int GetRealLineNumber(int pane, int lineIndex) const override
	{
		return valid(pane, lineIndex) ? m_realIndex[pane][lineIndex] : 0;
	}
	unsigned GetLineFlags(int pane, int lineIndex) const override
	{
		return valid(pane, lineIndex) ? m_flags[pane][lineIndex] : 0;
	}
	unsigned GetLineEol(int pane, int lineIndex) const override
	{
		if (!valid(pane, lineIndex))
			return EOL_NONE;
		// the line's ending, the file's unless its lines end in more than
		// one way; the last line has none when the file ends without one
		const Side &side = m_view->m_sides[pane];
		if (!side.hadFinalEol && m_realIndex[pane][lineIndex] == m_realCount[pane] - 1)
			return EOL_NONE;
		const QString eol = m_view->lineEol(pane,
			m_view->m_panes[pane]->document()->findBlockByNumber(lineIndex));
		if (eol == QStringLiteral("\r\n"))
			return EOL_CRLF;
		return eol == QStringLiteral("\r") ? EOL_CR : EOL_LF;
	}

private:
	bool valid(int pane, int lineIndex) const
	{
		return pane >= 0 && pane < m_view->m_paneCount && lineIndex >= 0
			&& lineIndex < static_cast<int>(m_flags[pane].size());
	}

	const FileCompareView *m_view;
	std::vector<unsigned> m_flags[3];
	std::vector<int> m_realIndex[3];
	int m_realCount[3] = {};
};

/**
 * The panes' lines as upstream's text buffers hold them, and what
 * CMergeDoc and DiffList tell about them: the difference a line is in, and
 * the differences inside the lines of a block.
 */
class FileCompareView::PaneLines
{
public:
	explicit PaneLines(FileCompareView &view);
	/** One side's text of a block, its last line's ending too
	    (CMergeEditView::SelDiffCopy). */
	QString diffText(int side, int blockIndex) const;

protected:
	/** WinMerge's CEPoint: a UTF-16 offset in a view line. */
	struct Point
	{
		int x = 0;
		int y = 0;
		bool operator==(const Point &other) const { return x == other.x && y == other.y; }
		bool operator!=(const Point &other) const { return !(*this == other); }
		bool operator<(const Point &other) const
		{
			return y < other.y || (y == other.y && x < other.x);
		}
	};
	/** WinMerge's WordDiff: where a difference inside the lines of a block
	    starts, and ends (past it), in each pane. */
	struct WordDiff
	{
		Point begin[3];
		Point end[3];
	};
	/** A pane's view lines as upstream's text buffer holds them: the text,
	    the line ending (none on a ghost line, nor after a last line
	    without one) and the ghost flag. */
	struct Lines
	{
		QStringList text;
		QStringList eol;
		QList<bool> ghost;
		int count() const { return static_cast<int>(text.size()); }
		int length(int y) const
		{
			return y >= 0 && y < count() ? static_cast<int>(text.at(y).size()) : 0;
		}
		int fullLength(int y) const
		{
			return y >= 0 && y < count()
				? static_cast<int>(text.at(y).size() + eol.at(y).size()) : 0;
		}
		bool isGhost(int y) const { return y >= 0 && y < count() && ghost.at(y); }
	};
	/** Text to put in, a line or part of one, the line ending there when
	    it ends. */
	struct Piece
	{
		QString text;
		QString eol;
		bool ends = false;
	};

	Lines readLines(int side) const;
	bool significant(int blockIndex) const;
	int lineToDiff(int line) const;
	int nextSignificantDiffFromLine(int line) const;
	int prevSignificantDiffFromLine(int line) const;
	int nextSignificantDiff(int blockIndex) const;
	int prevSignificantDiff(int blockIndex) const;
	int firstSignificantDiff() const;
	int lastSignificantDiff() const;
	std::vector<WordDiff> wordDiffsInBlock(int blockIndex, bool ignoreDiffOptions) const;
	std::vector<WordDiff> wordDiffsInRange(const int begin[3], const int end[3],
		bool ignoreDiffOptions) const;
	bool equalCurrentWordDiff(int pane, const Point &start, const Point &end) const;
	static QList<Piece> textBetween(const Lines &lines, const Point &start, Point end);
	static QString joined(const QList<Piece> &pieces);

	FileCompareView &m_view;
	const std::vector<Block> &m_blocks;
	Lines m_lines[3]; // the panes' lines, the target's kept as it is edited
};

/**
 * A copy with text selected (CMergeEditView::OnX2Y and
 * MergeDocDiffCopy.cpp): the differences the selection takes in, as the
 * copy granularity says, every difference it touches, the inline
 * differences it takes in whole, or the lines or the very characters it
 * selects; or by lines whatever it says (Copy Selected Lines). The
 * target's text changes as upstream's buffer changes it (DeleteText,
 * InsertText), each line touched replaced whole, in one undoable step, and
 * the files are compared again (FlushAndRescan). Differences copied whole
 * merge in place, as the current one does.
 */
class FileCompareView::SelectionCopy : public PaneLines
{
public:
	SelectionCopy(FileCompareView &view, int sourceSide, int targetSide);
	void run();
	/** OnX2Y with selectedLineOnly. */
	void runLines();
	/** OnUpdateX2Y past the read-only check: whether there is something to
	    copy, by the selection or the cursor. */
	bool canCopy() const;

private:
	void getSelectedDiffs(int &firstDiff, int &lastDiff) const;
	void getFullySelectedDiffs(int &firstDiff, int &lastDiff, int &firstWordDiff,
		int &lastWordDiff) const;
	Point correspondingPoint(const WordDiff &wdiff, const Point &pt, int targetPane,
		bool ptInDiff) const;
	void characterRange(int blockIndex, const Point &start, const Point &end,
		Point *srcStart, Point *srcEnd, Point *dstStart, Point *dstEnd) const;
	static int distance(const Lines &lines, const Point &pt1, const Point &pt2);
	static Point advance(const Lines &lines, Point pt, int distance);
	static int findWordDiffIndex(const std::vector<WordDiff> &worddiffs, const Point &pt,
		int pane, bool &inDiff);
	static bool pointInWordDiff(const WordDiff &wdiff, const Point &pt, int pane);
	void replaceText(const Point &start, Point end, const QList<Piece> &pieces);
	void replaceLines(int first, int last, QStringList texts, QStringList eols);
	void listCopy(int blockIndex);
	void lineListCopy(int blockIndex, int firstLine, int lastLine);
	bool inlineDiffListCopy(int blockIndex, int firstWordDiff, int lastWordDiff);
	void characterListCopy(int blockIndex, const Point &start, const Point &end);
	void copyMultipleList(int firstDiff, int lastDiff, int firstWordDiff = -1,
		int lastWordDiff = -1);
	void copyMultiplePartialList(int firstDiff, int lastDiff, bool character);
	void mergeInPlace(int firstDiff, int lastDiff);
	void finish();
	void resetTargetCursor();

	const int m_src;
	const int m_dst;
	const int m_active;
	Point m_start; // the selection, or the cursor, in the active pane
	Point m_end;
	bool m_selection = false;
	QTextCursor m_cursor; // the target's edits, one undoable step
	QList<bool> m_flagsBefore;
	bool m_edited = false;
	int m_topLine = INT_MAX; // the highest line edited
};

/**
 * CMergeDoc::Computelinediff and HighlightDiffRect: from the selection in a
 * pane, the next or the previous difference inside the lines, on to the
 * next difference past a block's last one, selected in every pane.
 */
class FileCompareView::LineDiffSelection : public PaneLines
{
public:
	LineDiffSelection(FileCompareView &view, int pane);
	/** The inline difference to select, its block's diff -1 when there is
	    none; m_curWordDiff is the caller's to set. */
	CurrentWordDiff compute(bool reversed);
	/** The inline difference F4 selected, while the pane's selection is
	    still it. */
	bool takeCurrent();
	void select();
	QString selectedText(int side) const;

private:
	void selectIn(int side);

	const int m_pane;
	Point m_first[3];
	Point m_second[3];
};

FileCompareView::PaneLines::PaneLines(FileCompareView &view)
	: m_view(view)
	, m_blocks(view.m_blocks)
{
	for (int side = 0; side < view.m_paneCount; ++side)
		m_lines[side] = readLines(side);
}

FileCompareView::SelectionCopy::SelectionCopy(FileCompareView &view, int sourceSide,
	int targetSide)
	: PaneLines(view)
	, m_src(sourceSide)
	, m_dst(targetSide)
	, m_active(view.m_activePane)
{
	const QTextCursor cursor = view.m_panes[m_active]->textCursor();
	const QTextDocument *doc = cursor.document();
	const auto point = [doc](int position) {
		const auto [x, y] = viewPointOf(doc, position);
		return Point{ x, y };
	};
	m_start = point(cursor.selectionStart());
	m_end = point(cursor.selectionEnd());
	m_selection = cursor.hasSelection();
}

/** OnX2Y's branch for a selection, or the inline difference F4 selected
    (EqualCurrentWordDiff). Upstream copies a column selection by its own
    rule, which is not here. */
void FileCompareView::SelectionCopy::run()
{
	COptionsMgr *mgr = GetOptionsMgr();
	const int granularity = mgr != nullptr ? mgr->GetInt(OPT_COPY_GRANULARITY) : Character;
	int firstDiff = -1;
	int lastDiff = -1;
	if (granularity == InlineDiff)
	{
		int firstWordDiff = -1;
		int lastWordDiff = -1;
		getFullySelectedDiffs(firstDiff, lastDiff, firstWordDiff, lastWordDiff);
		if (firstDiff != -1 && lastDiff != -1)
			copyMultipleList(firstDiff, lastDiff, firstWordDiff, lastWordDiff);
		return;
	}
	getSelectedDiffs(firstDiff, lastDiff);
	if (firstDiff == -1 || lastDiff == -1)
		return;
	if (granularity == Line || granularity == Character)
		copyMultiplePartialList(firstDiff, lastDiff, granularity == Character);
	else
		copyMultipleList(firstDiff, lastDiff);
}

void FileCompareView::SelectionCopy::runLines()
{
	if (m_selection || equalCurrentWordDiff(m_src, m_start, m_end))
	{
		int firstDiff = -1;
		int lastDiff = -1;
		getSelectedDiffs(firstDiff, lastDiff);
		if (firstDiff != -1 && lastDiff != -1)
			copyMultiplePartialList(firstDiff, lastDiff, false);
		return;
	}
	const int current = m_view.m_current >= 0
		? m_view.m_current : m_view.activeDiffAtLine(m_start.y);
	if (current == -1 || !significant(current))
		return;
	lineListCopy(current, m_start.y, m_start.y);
	finish();
}

bool FileCompareView::SelectionCopy::canCopy() const
{
	if (m_selection || equalCurrentWordDiff(m_active, m_start, m_end))
	{
		COptionsMgr *mgr = GetOptionsMgr();
		int firstDiff = -1;
		int lastDiff = -1;
		if (mgr != nullptr && mgr->GetInt(OPT_COPY_GRANULARITY) == InlineDiff)
		{
			int firstWordDiff = -1;
			int lastWordDiff = -1;
			getFullySelectedDiffs(firstDiff, lastDiff, firstWordDiff, lastWordDiff);
			return (firstDiff != -1 && lastDiff != -1)
				|| (firstWordDiff != -1 && lastWordDiff != -1);
		}
		getSelectedDiffs(firstDiff, lastDiff);
		return firstDiff != -1 && lastDiff != -1;
	}
	const int current = m_view.m_current;
	return m_view.activeDiffAtLine(m_start.y) >= 0 || (current >= 0 && significant(current));
}

FileCompareView::PaneLines::Lines FileCompareView::PaneLines::readLines(int side) const
{
	Lines lines;
	const QTextDocument *doc = m_view.m_panes[side]->document();
	QTextBlock lastReal = doc->lastBlock();
	while (lastReal.isValid() && isGhostBlock(lastReal))
		lastReal = lastReal.previous();
	const bool finalEol = m_view.m_sides[side].hadFinalEol;
	for (QTextBlock block = doc->begin(); block.isValid(); block = block.next())
	{
		const bool ghost = isGhostBlock(block);
		lines.text.append(ghost ? QString() : block.text());
		lines.eol.append(ghost || (block == lastReal && !finalEol)
			? QString() : m_view.lineEol(side, block));
		lines.ghost.append(ghost);
	}
	return lines;
}

/** A difference that counts (IsDiffSignificant); one merged in place is
    no more. */
bool FileCompareView::PaneLines::significant(int blockIndex) const
{
	const Block &block = m_blocks[blockIndex];
	return !block.trivial && !block.resolved;
}

/** DiffList::LineToDiff: the difference a view line is in, an ignored one
    too. */
int FileCompareView::PaneLines::lineToDiff(int line) const
{
	for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
		if (!m_blocks[b].resolved && line >= m_blocks[b].viewBegin
			&& line <= m_blocks[b].viewEnd)
			return b;
	return -1;
}

int FileCompareView::PaneLines::nextSignificantDiffFromLine(int line) const
{
	for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
		if (significant(b) && m_blocks[b].viewBegin >= line)
			return b;
	return -1;
}

int FileCompareView::PaneLines::prevSignificantDiffFromLine(int line) const
{
	for (int b = static_cast<int>(m_blocks.size()) - 1; b >= 0; --b)
		if (significant(b) && m_blocks[b].viewEnd <= line)
			return b;
	return -1;
}

/** DiffList::NextSignificantDiff and the others: by the differences that
    count, -1 past the last one. */
int FileCompareView::PaneLines::nextSignificantDiff(int blockIndex) const
{
	for (int b = blockIndex + 1; b < static_cast<int>(m_blocks.size()); ++b)
		if (significant(b))
			return b;
	return -1;
}

int FileCompareView::PaneLines::prevSignificantDiff(int blockIndex) const
{
	for (int b = blockIndex - 1; b >= 0; --b)
		if (significant(b))
			return b;
	return -1;
}

int FileCompareView::PaneLines::firstSignificantDiff() const
{
	return nextSignificantDiff(-1);
}

int FileCompareView::PaneLines::lastSignificantDiff() const
{
	return prevSignificantDiff(static_cast<int>(m_blocks.size()));
}

/** CMergeEditView::GetSelectedDiffs: the differences from the one the
    selection starts in, or the next, to the one it ends in, or the one
    before. */
void FileCompareView::SelectionCopy::getSelectedDiffs(int &firstDiff, int &lastDiff) const
{
	firstDiff = -1;
	lastDiff = -1;
	if (m_view.m_diffCount == 0)
		return;
	const int firstLine = m_start.y;
	const int lastLine = m_end.y;
	firstDiff = lineToDiff(firstLine);
	if (firstDiff == -1)
	{
		firstDiff = nextSignificantDiffFromLine(firstLine);
		if (firstDiff == -1)
			return;
	}
	lastDiff = lineToDiff(lastLine);
	if (lastDiff == -1)
		lastDiff = prevSignificantDiffFromLine(lastLine);
	if (lastDiff < firstDiff)
		firstDiff = -1;
}

/** CMergeEditView::GetFullySelectedDiffs: the differences, and the inline
    differences of the first and the last, the selection takes in whole;
    no inline difference (-1) when it takes in whole differences. */
void FileCompareView::SelectionCopy::getFullySelectedDiffs(int &firstDiff, int &lastDiff,
	int &firstWordDiff, int &lastWordDiff) const
{
	firstDiff = -1;
	lastDiff = -1;
	firstWordDiff = -1;
	lastWordDiff = -1;
	if (m_view.m_diffCount == 0)
		return;
	const Point &ptStart = m_start;
	const Point &ptEnd = m_end;
	const int firstLine = ptStart.y;
	const int lastLine = ptEnd.y;

	firstDiff = lineToDiff(firstLine);
	const bool firstLineIsNotInDiff = firstDiff == -1;
	if (firstDiff == -1)
	{
		firstDiff = nextSignificantDiffFromLine(firstLine);
		if (firstDiff == -1)
			return;
		firstWordDiff = 0;
	}
	lastDiff = lineToDiff(lastLine);
	const bool lastLineIsNotInDiff = lastDiff == -1;
	if (lastDiff == -1)
		lastDiff = prevSignificantDiffFromLine(lastLine);
	if (lastDiff < firstDiff)
	{
		firstDiff = -1;
		firstWordDiff = -1;
		return;
	}

	if (equalCurrentWordDiff(m_active, ptStart, ptEnd))
	{
		firstWordDiff = m_view.m_curWordDiff.wordDiff;
		lastWordDiff = firstWordDiff;
		return;
	}
	if (ptStart == ptEnd)
	{
		firstDiff = -1;
		lastDiff = -1;
		firstWordDiff = -1;
		lastWordDiff = -1;
		return;
	}
	const Block *di = &m_blocks[firstDiff];
	constexpr int LineLimit = 256;
	if ((lastLineIsNotInDiff
			&& (firstLineIsNotInDiff || (di->viewBegin == firstLine && ptStart.x == 0)))
		|| di->viewEnd - di->viewBegin > LineLimit)
	{
		firstWordDiff = -1;
		return;
	}

	if (firstWordDiff == -1)
	{
		const std::vector<WordDiff> worddiffs = wordDiffsInBlock(firstDiff, false);
		for (size_t i = 0; i < worddiffs.size(); ++i)
		{
			const Point &begin = worddiffs[i].begin[m_active];
			const Point &end = worddiffs[i].end[m_active];
			const int worddiffLen = end.x - begin.x;
			if (end.y > firstLine
				|| (firstLine == end.y && end.x - (worddiffLen == 0 ? 0 : 1) >= ptStart.x))
			{
				firstWordDiff = static_cast<int>(i);
				break;
			}
		}
		if (firstLine >= di->viewBegin && firstWordDiff == -1)
		{
			++firstDiff;
			firstWordDiff = 0;
		}
	}

	di = &m_blocks[lastDiff];
	const std::vector<WordDiff> worddiffs = wordDiffsInBlock(lastDiff, false);
	for (int i = static_cast<int>(worddiffs.size()) - 1; i >= 0; --i)
	{
		const Point &begin = worddiffs[i].begin[m_active];
		if (begin.y < lastLine || (lastLine == begin.y && begin.x + 1 <= ptEnd.x))
		{
			lastWordDiff = i;
			break;
		}
	}
	if (lastLine <= di->viewEnd && lastWordDiff == -1)
		--lastDiff;

	if ((firstDiff == lastDiff && lastWordDiff != -1 && lastWordDiff < firstWordDiff)
		|| lastDiff < firstDiff
		|| (firstDiff == lastDiff && firstWordDiff == -1 && lastWordDiff == -1))
	{
		firstDiff = -1;
		lastDiff = -1;
		firstWordDiff = -1;
		lastWordDiff = -1;
	}
}

/** CMergeDoc::GetWordDiffArrayInDiffBlock: a block's inline differences,
    worked out over the whole block, or line by line in one of more than
    21 lines (IsDiffPerLine). */
std::vector<FileCompareView::PaneLines::WordDiff>
FileCompareView::PaneLines::wordDiffsInBlock(int blockIndex, bool ignoreDiffOptions) const
{
	const Block &block = m_blocks[blockIndex];
	constexpr int LineLimit = 20;
	if (block.viewEnd - block.viewBegin <= LineLimit)
	{
		const int begin[3] = { block.viewBegin, block.viewBegin, block.viewBegin };
		const int end[3] = { block.viewEnd, block.viewEnd, block.viewEnd };
		return wordDiffsInRange(begin, end, ignoreDiffOptions);
	}
	std::vector<WordDiff> worddiffs;
	for (int line = block.viewBegin; line <= block.viewEnd; ++line)
	{
		const int range[3] = { line, line, line };
		const std::vector<WordDiff> perLine = wordDiffsInRange(range, range, ignoreDiffOptions);
		worddiffs.insert(worddiffs.end(), perLine.begin(), perLine.end());
	}
	return worddiffs;
}

/** CMergeDoc::GetWordDiffArrayInRange: the view lines of each pane joined
    with their endings and diffed at once; with ignoreDiffOptions, case
    and white space are not left out as the compare options say. */
std::vector<FileCompareView::PaneLines::WordDiff>
FileCompareView::PaneLines::wordDiffsInRange(const int begin[3], const int end[3],
	bool ignoreDiffOptions) const
{
	const int panes = m_view.m_paneCount;
	String str[3];
	std::vector<int> offsets[3]; // each line's first byte in str
	for (int file = 0; file < panes; ++file)
	{
		const Lines &lines = m_lines[file];
		if (end[file] >= lines.count())
			return {};
		offsets[file].push_back(0);
		for (int line = begin[file]; line <= end[file]; ++line)
		{
			const QByteArray bytes = (lines.text.at(line) + lines.eol.at(line)).toUtf8();
			str[file].append(bytes.constData(), bytes.size());
			offsets[file].push_back(offsets[file].back() + static_cast<int>(bytes.size()));
		}
	}

	DIFFOPTIONS options = lm::currentDiffOptions();
	if (m_view.m_ignoreEol)
		options.bIgnoreEol = true;
	const bool casitive = ignoreDiffOptions ? false : !options.bIgnoreCase;
	const strdiff::EolCompareMode eolMode = options.bIgnoreLineBreaks
		? strdiff::EOL_AS_SPACE
		: options.bIgnoreEol ? strdiff::EOL_IGNORE : strdiff::EOL_STRICT;
	const int xwhite = ignoreDiffOptions ? 0 : options.nIgnoreWhitespace;
	COptionsMgr *mgr = GetOptionsMgr();
	const int breakType = mgr != nullptr ? mgr->GetInt(OPT_BREAK_TYPE) : 1;
	const bool byteColoring = mgr == nullptr || !mgr->GetBool(OPT_BREAK_ON_WORDS);
	const std::vector<strdiff::wdiff> wdiffs = strdiff::ComputeWordDiffs(panes, str,
		casitive, eolMode, xwhite, options.bIgnoreNumbers, breakType, byteColoring);

	// a byte offset of the joined lines as a place in a line: one in the
	// line's ending is the next line's start, but past the last line
	std::vector<WordDiff> worddiffs;
	for (const strdiff::wdiff &wd : wdiffs)
	{
		WordDiff out;
		for (int file = 0; file < panes; ++file)
		{
			const Lines &lines = m_lines[file];
			const std::vector<int> &offset = offsets[file];
			const int lineBegin = begin[file];
			const int lineEnd = end[file];
			const auto place = [&](int line, int byteOffset, bool roundUp) {
				const QString &text = lines.text.at(line);
				if (byteOffset > text.toUtf8().size())
					return line < lines.count() - 1 ? Point{ 0, line + 1 }
													: Point{ lines.length(line), line };
				return Point{ u16Offset(text, byteOffset, roundUp), line };
			};
			int line = lineBegin;
			for (; line < lineEnd; ++line)
				if (wd.begin[file] == offset[line - lineBegin]
					|| wd.begin[file] < offset[line - lineBegin + 1])
					break;
			out.begin[file] = place(line, wd.begin[file] - offset[line - lineBegin], false);
			for (; line < lineEnd; ++line)
				if (wd.end[file] + 1 == offset[line - lineBegin]
					|| wd.end[file] + 1 < offset[line - lineBegin + 1])
					break;
			out.end[file] = place(line, wd.end[file] + 1 - offset[line - lineBegin], true);
		}
		worddiffs.push_back(out);
	}
	return worddiffs;
}

/** GetDistance: the characters from one place to a later one, the line
    endings counted. */
int FileCompareView::SelectionCopy::distance(const Lines &lines, const Point &pt1,
	const Point &pt2)
{
	int result = 0;
	for (int y = pt1.y; y <= pt2.y; ++y)
	{
		result += lines.fullLength(y);
		if (y == pt1.y)
			result -= pt1.x;
		if (y == pt2.y)
			result -= lines.fullLength(y) - pt2.x;
	}
	return qMax(0, result);
}

/** Advance: so many characters on from a place, stopping at a ghost line
    and at the end of the last line. */
FileCompareView::SelectionCopy::Point FileCompareView::SelectionCopy::advance(
	const Lines &lines, Point pt, int distance)
{
	while (distance > 0)
	{
		if (lines.isGhost(pt.y))
			break;
		if (pt.x + distance > lines.length(pt.y))
		{
			distance -= lines.fullLength(pt.y) - pt.x;
			pt.x = 0;
			++pt.y;
			if (pt.y >= lines.count())
			{
				pt.y = qMax(0, lines.count() - 1);
				pt.x = lines.length(pt.y);
				break;
			}
		}
		else
		{
			pt.x += distance;
			distance = 0;
		}
	}
	return pt;
}

/** FindWordDiffIndex: the inline difference a place is in, or the last
    before it; -1 for none. */
int FileCompareView::SelectionCopy::findWordDiffIndex(const std::vector<WordDiff> &worddiffs,
	const Point &pt, int pane, bool &inDiff)
{
	int wordDiffIndex = -1;
	inDiff = false;
	for (int i = 0; i < static_cast<int>(worddiffs.size()); ++i)
	{
		const Point &begin = worddiffs[i].begin[pane];
		const Point &end = worddiffs[i].end[pane];
		if (pt.y > begin.y || (pt.y == begin.y && pt.x >= begin.x))
		{
			if (pt.y < end.y || (pt.y == end.y && pt.x < end.x))
			{
				wordDiffIndex = i;
				inDiff = true;
				break;
			}
			if ((pt.y == end.y && pt.x >= end.x) || pt.y > end.y)
				wordDiffIndex = i;
		}
	}
	return wordDiffIndex;
}

bool FileCompareView::SelectionCopy::pointInWordDiff(const WordDiff &wdiff, const Point &pt,
	int pane)
{
	const Point &begin = wdiff.begin[pane];
	const Point &end = wdiff.end[pane];
	return (pt.y > begin.y || (pt.y == begin.y && pt.x >= begin.x))
		&& (pt.y < end.y || (pt.y == end.y && pt.x < end.x));
}

/** CalculateCorrespondingPoint: a place of the active pane in another,
    by the inline difference it is in or comes after. */
FileCompareView::SelectionCopy::Point FileCompareView::SelectionCopy::correspondingPoint(
	const WordDiff &wdiff, const Point &pt, int targetPane, bool ptInDiff) const
{
	const Lines &bufActive = m_lines[m_active];
	const Lines &bufTarget = m_lines[targetPane];
	if (ptInDiff)
	{
		const int distanceFromBegin = distance(bufActive, wdiff.begin[m_active], pt);
		const int targetWordDiffLength =
			distance(bufTarget, wdiff.begin[targetPane], wdiff.end[targetPane]);
		Point ptTarget = advance(bufTarget, wdiff.begin[targetPane],
			qMin(distanceFromBegin, targetWordDiffLength));
		if (!pointInWordDiff(wdiff, ptTarget, targetPane))
			ptTarget = wdiff.end[targetPane];
		return ptTarget;
	}
	const int distanceFromEnd = distance(bufActive, wdiff.end[m_active], pt);
	return advance(bufTarget, wdiff.end[targetPane], distanceFromEnd);
}

/** CMergeDoc::GetCharacterRange: the selection's start and end in the
    source and in the target, within the block. */
void FileCompareView::SelectionCopy::characterRange(int blockIndex, const Point &ptStart,
	const Point &ptEnd, Point *srcStart, Point *srcEnd, Point *dstStart, Point *dstEnd) const
{
	const Block &cd = m_blocks[blockIndex];
	const int cd_dbegin = cd.viewBegin;
	const int cd_dend = cd.viewEnd;
	const std::vector<WordDiff> worddiffs = wordDiffsInBlock(blockIndex, true);
	const Lines &active = m_lines[m_active];
	// LF_DIFF: a real line of a difference
	const auto inDiff = [this, &active](int line) {
		if (active.isGhost(line))
			return false;
		for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
			if (significant(b) && line >= m_blocks[b].viewBegin && line <= m_blocks[b].viewEnd)
				return true;
		return false;
	};

	int firstWordDiff = -1;
	bool firstWordDiffIn = false;
	if (inDiff(ptStart.y))
		firstWordDiff = findWordDiffIndex(worddiffs, ptStart, m_active, firstWordDiffIn);
	int lastWordDiff = -1;
	bool lastWordDiffIn = false;
	if (inDiff(ptEnd.y))
		lastWordDiff = findWordDiffIndex(worddiffs, ptEnd, m_active, lastWordDiffIn);

	Point ptDstStart, ptDstEnd, ptSrcStart, ptSrcEnd;
	if (firstWordDiff == -1)
	{
		if (ptStart.y < cd_dbegin)
		{
			ptSrcStart = { 0, cd_dbegin };
			ptDstStart = ptSrcStart;
		}
		else
		{
			ptSrcStart = ptStart;
			ptDstStart = ptStart;
			if (m_src == m_active)
				ptDstStart.x = qMin(ptDstStart.x, m_lines[m_dst].length(ptDstStart.y));
			else
				ptSrcStart.x = qMin(ptSrcStart.x, m_lines[m_src].length(ptSrcStart.y));
		}
	}
	else
	{
		const WordDiff &wdiffFirst = worddiffs[firstWordDiff];
		if (m_src == m_active)
		{
			ptDstStart = correspondingPoint(wdiffFirst, ptStart, m_dst, firstWordDiffIn);
			ptSrcStart = ptStart;
		}
		else
		{
			ptSrcStart = correspondingPoint(wdiffFirst, ptStart, m_src, firstWordDiffIn);
			ptDstStart = ptStart;
		}
	}
	if (lastWordDiff == -1)
	{
		if (ptEnd.y > cd_dend)
		{
			ptDstEnd = { 0, cd_dend + 1 };
			ptSrcEnd = { 0, cd_dend + 1 };
		}
		else
		{
			ptDstEnd = ptEnd;
			ptSrcEnd = ptEnd;
			if (m_src == m_active)
				ptDstEnd.x = qMin(ptDstEnd.x, m_lines[m_dst].length(ptDstEnd.y));
			else
				ptSrcEnd.x = qMin(ptSrcEnd.x, m_lines[m_src].length(ptSrcEnd.y));
		}
	}
	else
	{
		const WordDiff &wdiffLast = worddiffs[lastWordDiff];
		if (m_src == m_active)
		{
			ptDstEnd = correspondingPoint(wdiffLast, ptEnd, m_dst, lastWordDiffIn);
			ptSrcEnd = ptEnd;
		}
		else
		{
			ptSrcEnd = correspondingPoint(wdiffLast, ptEnd, m_src, lastWordDiffIn);
			ptDstEnd = ptEnd;
		}
	}
	if (ptDstStart.y > cd_dend)
		ptDstStart = { 0, cd_dend + 1 };
	if (ptSrcStart.y > cd_dend)
		ptSrcStart = { 0, cd_dend + 1 };
	if (ptDstEnd.y < ptDstStart.y)
		ptDstEnd.y = ptDstStart.y;
	if (ptSrcEnd.y < ptSrcStart.y)
		ptSrcEnd.y = ptSrcStart.y;
	if (ptDstEnd.y > cd_dend)
		ptDstEnd = { 0, cd_dend + 1 };
	if (ptSrcEnd.y > cd_dend)
		ptSrcEnd = { 0, cd_dend + 1 };
	*srcStart = ptSrcStart;
	*srcEnd = ptSrcEnd;
	*dstStart = ptDstStart;
	*dstEnd = ptDstEnd;
}

/** GetTextWithoutEmptys: the text from one place to another, ghost lines
    left out. */
QList<FileCompareView::PaneLines::Piece> FileCompareView::PaneLines::textBetween(
	const Lines &lines, const Point &start, Point end)
{
	QList<Piece> pieces;
	if (end < start)
		end = start;
	for (int y = start.y; y <= end.y && y < lines.count(); ++y)
	{
		if (lines.ghost.at(y))
			continue;
		const int from = y == start.y ? start.x : 0;
		if (y == end.y)
			pieces.append({ lines.text.at(y).mid(from, qMax(0, end.x - from)), QString(), false });
		else
			pieces.append({ lines.text.at(y).mid(from), lines.eol.at(y),
				!lines.eol.at(y).isEmpty() });
	}
	return pieces;
}

/** CGhostTextBuffer's DeleteText and InsertText on the target: the pieces
    in place of its text from start to end. An end on a ghost line goes on
    to the next real line (DeleteText2), and text put in on a ghost line
    that does not end its line gets a line ending (InsertText). */
void FileCompareView::SelectionCopy::replaceText(const Point &start, Point end,
	const QList<Piece> &pieces)
{
	const Lines &dst = m_lines[m_dst];
	const int count = dst.count();
	if (end < start)
		end = start;
	while (end.y < count && dst.ghost.at(end.y))
		end = { 0, end.y + 1 };
	const bool startGhost = dst.isGhost(start.y);

	QList<Piece> parts;
	if (start.y < count && !startGhost)
		parts.append({ dst.text.at(start.y).left(start.x), QString(), false });
	parts += pieces;
	bool hasText = false;
	bool endsLine = false;
	for (const Piece &piece : pieces)
	{
		if (!piece.text.isEmpty())
		{
			hasText = true;
			endsLine = false;
		}
		if (piece.ends)
		{
			hasText = true;
			endsLine = true;
		}
	}
	if (startGhost && hasText && !endsLine && end.y < count)
		parts.append({ QString(), m_view.m_sides[m_dst].eol, true });
	if (end.y < count)
		parts.append({ dst.text.at(end.y).mid(end.x), dst.eol.at(end.y), true });

	// the lines they make, one without an ending (CGhostTextBuffer gives a
	// real line that lacks one the file's)
	QStringList texts;
	QStringList eols;
	QString line;
	for (const Piece &part : parts)
	{
		line += part.text;
		if (part.ends)
		{
			texts.append(line);
			eols.append(part.eol);
			line.clear();
		}
	}
	if (!line.isEmpty())
	{
		texts.append(line);
		eols.append(QString());
	}

	// from the start's line to the end's, which ends before the first
	// line past the target's
	const int first = qMin(start.y, count);
	const int last = qMin(end.y, count - 1);
	QStringList oldTexts;
	QStringList oldEols;
	for (int y = first; y <= last; ++y)
		if (!dst.ghost.at(y))
		{
			oldTexts.append(dst.text.at(y));
			oldEols.append(dst.eol.at(y));
		}
	if (texts == oldTexts && eols == oldEols)
		return;
	replaceLines(first, last, texts, eols);
}

/** The target's view lines first..last (none when last < first) replaced
    by real lines, in its document as one undoable step with the copy's
    other edits, and in the lines kept of it. */
void FileCompareView::SelectionCopy::replaceLines(int first, int last, QStringList texts,
	QStringList eols)
{
	QTextDocument *doc = m_view.m_panes[m_dst]->document();
	if (!m_edited)
	{
		m_edited = true;
		for (QTextBlock b = doc->begin(); b.isValid(); b = b.next())
			m_flagsBefore.append(b.userData() != nullptr);
		m_view.m_syncing = true;
		m_cursor = QTextCursor(doc);
		// (where undo puts the cursor back)
		m_cursor.setPosition(
			doc->findBlockByNumber(qMin(first, doc->blockCount() - 1)).position());
		m_cursor.beginEditBlock();
	}
	m_topLine = qMin(m_topLine, first);
	const int blocks = doc->blockCount();
	const auto endOf = [](const QTextBlock &block) {
		return block.position() + block.length() - 1;
	};
	const QString joined = texts.join(QChar('\n'));
	if (last >= first)
	{
		if (!texts.isEmpty())
		{
			m_cursor.setPosition(doc->findBlockByNumber(first).position());
			m_cursor.setPosition(endOf(doc->findBlockByNumber(last)), QTextCursor::KeepAnchor);
			m_cursor.insertText(joined);
		}
		else if (last + 1 < blocks)
		{
			m_cursor.setPosition(doc->findBlockByNumber(first).position());
			m_cursor.setPosition(doc->findBlockByNumber(last + 1).position(),
				QTextCursor::KeepAnchor);
			m_cursor.removeSelectedText();
		}
		else if (first > 0)
		{
			m_cursor.setPosition(endOf(doc->findBlockByNumber(first - 1)));
			m_cursor.setPosition(endOf(doc->findBlockByNumber(last)), QTextCursor::KeepAnchor);
			m_cursor.removeSelectedText();
		}
		else
		{
			// the whole file: an empty line stays, as a document has one
			m_cursor.select(QTextCursor::Document);
			m_cursor.removeSelectedText();
			texts = QStringList{ QString() };
			eols = QStringList{ QString() };
		}
	}
	else if (texts.isEmpty())
	{
		return;
	}
	else if (first < blocks)
	{
		m_cursor.setPosition(doc->findBlockByNumber(first).position());
		m_cursor.insertText(joined + QChar('\n'));
	}
	else
	{
		m_cursor.movePosition(QTextCursor::End);
		m_cursor.insertText(QChar('\n') + joined);
	}

	Lines &dst = m_lines[m_dst];
	for (int y = last; y >= first; --y)
	{
		dst.text.removeAt(y);
		dst.eol.removeAt(y);
		dst.ghost.removeAt(y);
	}
	for (int k = 0; k < texts.size(); ++k)
	{
		dst.text.insert(first + k, texts.at(k));
		dst.eol.insert(first + k, eols.at(k));
		dst.ghost.insert(first + k, false);
	}
	// the lines take their endings along, as applyBlockCopy has them
	for (int k = 0; k < texts.size(); ++k)
	{
		const QTextBlock block = doc->findBlockByNumber(first + k);
		QTextBlockFormat format = block.blockFormat();
		m_view.setBlockEol(format, m_dst, eols.at(k));
		QTextCursor line(block);
		line.setBlockFormat(format);
	}
	m_view.applyGhostFlags(m_dst, dst.ghost);
}

/** CMergeDoc::ListCopy: the block's lines of the source in place of the
    target's. */
void FileCompareView::SelectionCopy::listCopy(int blockIndex)
{
	if (m_blocks[blockIndex].resolved)
		return;
	const Point start{ 0, m_blocks[blockIndex].viewBegin };
	const Point end{ 0, m_blocks[blockIndex].viewEnd + 1 };
	replaceText(start, end, textBetween(m_lines[m_src], start, end));
}

/** CMergeDoc::LineListCopy: the source's lines in place of the target's,
    on the block's view lines from firstLine to lastLine (its last for
    -1). */
void FileCompareView::SelectionCopy::lineListCopy(int blockIndex, int firstLine, int lastLine)
{
	const Block &cd = m_blocks[blockIndex];
	if (cd.resolved)
		return;
	const int begin = qMax(firstLine, cd.viewBegin);
	const int limit = lastLine < 0 || lastLine > cd.viewEnd ? cd.viewEnd : lastLine;
	if (begin > limit)
		return;
	const Point start{ 0, begin };
	const Point end{ 0, limit + 1 };
	replaceText(start, end, textBetween(m_lines[m_src], start, end));
}

/** CMergeDoc::InlineDiffListCopy: the source's text of the block's inline
    differences firstWordDiff to lastWordDiff (all for -1) in place of the
    target's, the text between them kept. False when the block has none. */
bool FileCompareView::SelectionCopy::inlineDiffListCopy(int blockIndex, int firstWordDiff,
	int lastWordDiff)
{
	const Block &cd = m_blocks[blockIndex];
	if (cd.resolved)
		return true;
	const std::vector<WordDiff> worddiffs = wordDiffsInBlock(blockIndex, false);
	if (worddiffs.empty())
		return false;
	if (cd.end[m_src] < cd.begin[m_src])
	{
		listCopy(blockIndex);
		return true;
	}
	const int size = static_cast<int>(worddiffs.size());
	firstWordDiff = firstWordDiff == -1 ? 0 : qBound(0, firstWordDiff, size - 1);
	lastWordDiff = lastWordDiff == -1 ? size - 1 : qBound(0, lastWordDiff, size - 1);

	QList<Piece> pieces;
	Point from = worddiffs[firstWordDiff].begin[m_dst];
	for (int i = firstWordDiff; i <= lastWordDiff; ++i)
	{
		pieces += textBetween(m_lines[m_dst], from, worddiffs[i].begin[m_dst]);
		pieces += textBetween(m_lines[m_src], worddiffs[i].begin[m_src], worddiffs[i].end[m_src]);
		from = worddiffs[i].end[m_dst];
	}
	replaceText(worddiffs[firstWordDiff].begin[m_dst], worddiffs[lastWordDiff].end[m_dst], pieces);
	return true;
}

/** CMergeDoc::CharacterListCopy: the source's text the selection takes in
    within the block, in place of the target's. */
void FileCompareView::SelectionCopy::characterListCopy(int blockIndex, const Point &start,
	const Point &end)
{
	if (m_blocks[blockIndex].resolved)
		return;
	Point srcStart, srcEnd, dstStart, dstEnd;
	characterRange(blockIndex, start, end, &srcStart, &srcEnd, &dstStart, &dstEnd);
	replaceText(dstStart, dstEnd, textBetween(m_lines[m_src], srcStart, srcEnd));
}

/** CMergeDoc::CopyMultipleList: the differences firstDiff to lastDiff, the
    first from its inline difference firstWordDiff and the last up to
    lastWordDiff when they are given; bottom up, as upstream copies. */
void FileCompareView::SelectionCopy::copyMultipleList(int firstDiff, int lastDiff,
	int firstWordDiff, int lastWordDiff)
{
	lastDiff = qMin(static_cast<int>(m_blocks.size()) - 1, lastDiff);
	firstDiff = qMax(0, firstDiff);
	if (firstDiff > lastDiff)
		return;
	if (m_view.hasInvisibleLines(firstDiff, lastDiff))
	{
		showCannotCopyInvisibleLinesError(&m_view);
		return;
	}
	if (firstWordDiff <= 0 && lastWordDiff == -1)
	{
		mergeInPlace(firstDiff, lastDiff);
		return;
	}
	if (!inlineDiffListCopy(lastDiff, firstDiff == lastDiff ? firstWordDiff : 0, lastWordDiff))
		return;
	for (int i = lastDiff - 1; i >= firstDiff; --i)
	{
		if (!significant(i))
			continue;
		if (i > firstDiff || firstWordDiff <= 0)
			listCopy(i);
		else if (!inlineDiffListCopy(firstDiff, firstWordDiff, -1))
			break;
	}
	finish();
}

/** CMergeDoc::CopyMultiplePartialList: the differences firstDiff to
    lastDiff, the first from the selection's start and the last up to its
    end, by lines or by characters. LibreMerge: upstream copies the first
    whole when the selection starts on the file's first line
    (firstLineDiff <= 0), which by characters copies what lies before the
    selection's start on that line; here the first is copied from the
    start, which comes to the whole difference whenever the selection
    starts before it. */
void FileCompareView::SelectionCopy::copyMultiplePartialList(int firstDiff, int lastDiff,
	bool character)
{
	lastDiff = qMin(static_cast<int>(m_blocks.size()) - 1, lastDiff);
	firstDiff = qMax(0, firstDiff);
	if (firstDiff > lastDiff)
		return;
	const int firstLineDiff = m_start.y;
	const int lastLineDiff = m_end.x == 0 ? m_end.y - 1 : m_end.y;
	if (m_view.hasInvisibleLines(firstDiff, lastDiff))
	{
		showCannotCopyInvisibleLinesError(&m_view);
		return;
	}
	// (F4's difference of no length at the file's very start: the current
	// difference goes whole)
	if (firstLineDiff <= 0 && lastLineDiff == -1)
	{
		const int current = m_view.m_current >= 0
			? m_view.m_current : m_view.activeDiffAtLine(m_start.y);
		if (current >= 0)
			listCopy(current);
	}
	else if (!character)
		lineListCopy(lastDiff, firstDiff == lastDiff ? firstLineDiff : 0, lastLineDiff);
	else
		characterListCopy(lastDiff, m_start, m_end);
	for (int i = lastDiff - 1; i >= firstDiff; --i)
	{
		if (!significant(i))
			continue;
		if (i > firstDiff)
			listCopy(i);
		else if (!character)
			lineListCopy(firstDiff, firstLineDiff, -1);
		else
			characterListCopy(firstDiff, m_start, Point{ 0, m_blocks[i].viewEnd + 1 });
	}
	finish();
}

/** Whole differences, the last even an ignored one as upstream has it,
    merged in place as copyAllFrom merges them. */
void FileCompareView::SelectionCopy::mergeInPlace(int firstDiff, int lastDiff)
{
	bool first = true;
	for (int b = firstDiff; b <= lastDiff; ++b)
	{
		if (m_blocks[b].resolved || (b != lastDiff && m_blocks[b].trivial))
			continue;
		// one undoable step for them all
		m_view.applyBlockCopy(b, m_src, m_dst, !first);
		first = false;
	}
	if (first)
		return;
	m_view.refreshSideMaps(m_dst);
	m_view.setSideModified(m_dst, true);
	m_view.applyHiddenLines();
	m_view.setCurrentDiff(-1);
	resetTargetCursor();
	m_view.applyHighlights();
	m_view.updateStatus();
	// FlushAndRescan tells when the files are now identical
	emit m_view.rescanned();
}

/** The edits as one undoable step, which selects the difference again
    when undone, and the files compared again (FlushAndRescan). */
void FileCompareView::SelectionCopy::finish()
{
	if (!m_edited)
		return;
	m_cursor.endEditBlock();
	m_view.m_syncing = false;
	m_view.tagLastCommand(m_dst, false, m_flagsBefore, m_lines[m_dst].ghost);
	for (int k = m_view.m_undoOrder.size() - 1; k >= 0; --k)
		if (m_view.m_undoOrder[k].side == m_dst)
		{
			m_view.m_undoOrder[k].merge = true;
			m_view.m_undoOrder[k].viewLine = m_topLine;
			break;
		}
	m_view.setSideModified(m_dst, true);
	m_view.recompare();
	resetTargetCursor();
	// which tells when the files are now identical
	emit m_view.rescanned();
}

/** CopyMultipleList's last steps: the target's cursor at the start of its
    line, nothing selected there. */
void FileCompareView::SelectionCopy::resetTargetCursor()
{
	DiffTextEdit *pane = m_view.m_panes[m_dst];
	QTextCursor cursor = pane->textCursor();
	cursor.setPosition(cursor.block().position());
	m_view.m_syncing = true;
	pane->setTextCursor(cursor);
	m_view.m_syncing = false;
}

bool FileCompareView::PaneLines::equalCurrentWordDiff(int pane, const Point &start,
	const Point &end) const
{
	const CurrentWordDiff &current = m_view.m_curWordDiff;
	return current.pane == pane && current.startChar == start.x && current.startLine == start.y
		&& current.endChar == end.x && current.endLine == end.y;
}

/** The pieces as one text, with their line endings. */
QString FileCompareView::PaneLines::joined(const QList<Piece> &pieces)
{
	QString text;
	for (const Piece &piece : pieces)
		text += piece.text + piece.eol;
	return text;
}

QString FileCompareView::PaneLines::diffText(int side, int blockIndex) const
{
	const Block &block = m_blocks[blockIndex];
	const Lines &lines = m_lines[side];
	return joined(textBetween(lines, Point{ 0, block.viewBegin },
			Point{ lines.length(block.viewEnd), block.viewEnd }))
		+ (block.viewEnd < lines.count() ? lines.eol.at(block.viewEnd) : QString());
}

FileCompareView::LineDiffSelection::LineDiffSelection(FileCompareView &view, int pane)
	: PaneLines(view)
	, m_pane(pane)
{
}

FileCompareView::CurrentWordDiff FileCompareView::LineDiffSelection::compute(bool reversed)
{
	CurrentWordDiff result;
	const int blockCount = static_cast<int>(m_blocks.size());
	if (blockCount == 0 || m_view.m_diffStale)
		return result;

	const QTextCursor cursor = m_view.m_panes[m_pane]->textCursor();
	const QTextDocument *doc = cursor.document();
	const auto [startX, startY] = viewPointOf(doc, cursor.selectionStart());
	const auto [endX, endY] = viewPointOf(doc, cursor.selectionEnd());
	Point ptStart{ startX, startY };
	const Point ptEnd{ endX, endY };
	const Lines &active = m_lines[m_pane];

	int nWordDiff = 0;
	std::vector<WordDiff> worddiffs;
	int nDiff = lineToDiff(ptStart.y);
	// (an ignored difference is not gone through)
	if (nDiff != -1 && !significant(nDiff))
		nDiff = -1;
	if (nDiff != -1)
		worddiffs = wordDiffsInBlock(nDiff, false);

	// the inline difference at the selection, or the next one past that
	if (!worddiffs.empty())
	{
		const int size = static_cast<int>(worddiffs.size());
		bool goToNextWordDiff = true;
		if (equalCurrentWordDiff(m_pane, ptStart, ptEnd))
		{
			nWordDiff = m_view.m_curWordDiff.wordDiff;
		}
		else
		{
			nWordDiff = reversed ? size - 1 : 0;
			for (; nWordDiff >= 0 && nWordDiff < size; nWordDiff += reversed ? -1 : 1)
			{
				const WordDiff &worddiff = worddiffs[nWordDiff];
				if (worddiff.begin[m_pane].y > ptStart.y || ptStart.y > worddiff.end[m_pane].y)
					continue;
				const int begin = worddiff.begin[m_pane].y < ptStart.y
					? 0 : worddiff.begin[m_pane].x;
				const int end = worddiff.end[m_pane].y > ptStart.y
					? active.length(ptStart.y) : worddiff.end[m_pane].x;
				const bool inside = begin <= ptStart.x && ptStart.x <= end;
				if (inside || (reversed ? ptStart.x >= end : ptStart.x <= begin))
				{
					goToNextWordDiff = false;
					break;
				}
			}
		}
		if (goToNextWordDiff)
		{
			if (!reversed)
			{
				if (nWordDiff < size)
					++nWordDiff;
				if (nWordDiff == size)
				{
					ptStart.y = m_blocks[nDiff].viewEnd;
					worddiffs.clear();
				}
			}
			else if (nWordDiff <= 0)
			{
				ptStart.y = m_blocks[nDiff].viewBegin;
				worddiffs.clear();
			}
			else
			{
				--nWordDiff;
			}
		}
	}

	// or the next difference's first one, the previous one's last; from a
	// line of no difference or of an ignored one, the one after or before
	// it; round the file, by the differences that count, and none when
	// none does
	if (worddiffs.empty())
	{
		nDiff = lineToDiff(ptStart.y);
		if (!reversed)
		{
			nDiff = nDiff == -1 || !significant(nDiff)
				? nextSignificantDiffFromLine(ptStart.y) : nextSignificantDiff(nDiff);
			if (nDiff == -1)
				nDiff = firstSignificantDiff();
		}
		else
		{
			nDiff = nDiff == -1 || !significant(nDiff)
				? prevSignificantDiffFromLine(ptStart.y) : prevSignificantDiff(nDiff);
			if (nDiff == -1)
				nDiff = lastSignificantDiff();
		}
		if (nDiff == -1)
			return result;
		worddiffs = wordDiffsInBlock(nDiff, false);
		nWordDiff = reversed ? static_cast<int>(worddiffs.size()) - 1 : 0;
		// none in it: its first line
		if (worddiffs.empty())
		{
			const int line = m_blocks[nDiff].viewBegin;
			for (int side = 0; side < m_view.m_paneCount; ++side)
			{
				m_first[side] = Point{ 0, line };
				m_second[side] = Point{ 0, line < active.count() - 1 ? line + 1 : line };
			}
			nWordDiff = -1;
		}
	}

	if (nWordDiff != -1)
		for (int side = 0; side < m_view.m_paneCount; ++side)
		{
			m_first[side] = worddiffs[nWordDiff].begin[side];
			m_second[side] = worddiffs[nWordDiff].end[side];
		}

	result.pane = m_pane;
	result.startChar = m_first[m_pane].x;
	result.startLine = m_first[m_pane].y;
	result.endChar = m_second[m_pane].x;
	result.endLine = m_second[m_pane].y;
	result.diff = nDiff;
	result.wordDiff = nWordDiff;
	result.wordDiffCount = static_cast<int>(worddiffs.size());
	return result;
}

/** CMergeDoc::AddToSubstitutionFilters: the inline difference already
    selected, without moving on to the next one. */
bool FileCompareView::LineDiffSelection::takeCurrent()
{
	const CurrentWordDiff &current = m_view.m_curWordDiff;
	const QTextCursor cursor = m_view.m_panes[m_pane]->textCursor();
	if (!cursor.hasSelection() || current.diff < 0
		|| current.diff >= static_cast<int>(m_blocks.size()) || current.wordDiff < 0)
		return false;
	const QTextDocument *doc = cursor.document();
	const auto [startX, startY] = viewPointOf(doc, cursor.selectionStart());
	const auto [endX, endY] = viewPointOf(doc, cursor.selectionEnd());
	if (!equalCurrentWordDiff(m_pane, Point{ startX, startY }, Point{ endX, endY }))
		return false;
	const std::vector<WordDiff> worddiffs = wordDiffsInBlock(current.diff, false);
	if (current.wordDiff >= static_cast<int>(worddiffs.size()))
		return false;
	for (int side = 0; side < m_view.m_paneCount; ++side)
	{
		m_first[side] = worddiffs[current.wordDiff].begin[side];
		m_second[side] = worddiffs[current.wordDiff].end[side];
	}
	return true;
}

/** HighlightDiffRect in every pane, the active pane's scroll the one the
    others take. */
void FileCompareView::LineDiffSelection::select()
{
	m_view.m_syncing = true;
	for (int side = 0; side < m_view.m_paneCount; ++side)
		if (side != m_pane)
			selectIn(side);
	selectIn(m_pane);
	const int top = m_view.m_panes[m_pane]->verticalScrollBar()->value();
	const int left = m_view.m_panes[m_pane]->horizontalScrollBar()->value();
	for (int side = 0; side < m_view.m_paneCount; ++side)
	{
		m_view.m_panes[side]->verticalScrollBar()->setValue(top);
		m_view.m_panes[side]->horizontalScrollBar()->setValue(left);
	}
	m_view.m_syncing = false;
}

void FileCompareView::LineDiffSelection::selectIn(int side)
{
	QTextDocument *doc = m_view.m_panes[side]->document();
	const auto position = [doc](const Point &pt) {
		const QTextBlock block = doc->findBlockByNumber(qBound(0, pt.y, doc->blockCount() - 1));
		return block.position() + qBound(0, pt.x, block.length() - 1);
	};
	QTextCursor cursor(doc);
	cursor.setPosition(position(m_first[side]));
	cursor.setPosition(position(m_second[side]), QTextCursor::KeepAnchor);
	m_view.m_panes[side]->setTextCursor(cursor);
}

QString FileCompareView::LineDiffSelection::selectedText(int side) const
{
	return joined(textBetween(m_lines[side], m_first[side], m_second[side]));
}

FileCompareView::~FileCompareView() = default;

FileCompareView::FileCompareView(QWidget *parent)
	: QWidget(parent)
	, m_displayFilter(std::make_unique<LineFilterHelper>())
{
	auto *layout = new QVBoxLayout(this);
	m_layout = layout;
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	// the automatic rescan's wait after typing (RESCAN_TIMEOUT), then
	// RescanIfNeeded: not again when a rescan ran within that second
	m_rescanTimer = new QTimer(this);
	m_rescanTimer->setSingleShot(true);
	m_rescanTimer->setInterval(1000);
	connect(m_rescanTimer, &QTimer::timeout, this, [this]() {
		if (m_diffStale && (!m_lastRescan.isValid() || m_lastRescan.elapsed() >= 1000))
			rescan();
	});

	auto *toolbar = new QToolBar(this);
	toolbar->setIconSize(QSize(16, 16));
	toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
	// keyboard shortcuts live on the main window's menu (they route to
	// the current tab); the toolbar only mentions them in tooltips
	auto addToolAction = [this, toolbar](lm::Icon icon, const char *source,
		const QKeySequence &shortcut, auto slot) -> QAction * {
		QAction *action = lm::addToolbarAction(toolbar, icon, staticMetaObject, source, shortcut);
		connect(action, &QAction::triggered, this, slot);
		return action;
	};
	addToolAction(lm::Icon::FirstDiff, QT_TR_NOOP("First Difference"),
		QKeySequence(Qt::ALT | Qt::Key_Home), [this]() { gotoFirstDiff(); });
	addToolAction(lm::Icon::PrevDiff, QT_TR_NOOP("Previous Difference"),
		QKeySequence(Qt::ALT | Qt::Key_Up), [this]() { gotoPrevDiff(); });
	addToolAction(lm::Icon::NextDiff, QT_TR_NOOP("Next Difference"),
		QKeySequence(Qt::ALT | Qt::Key_Down), [this]() { gotoNextDiff(); });
	addToolAction(lm::Icon::LastDiff, QT_TR_NOOP("Last Difference"),
		QKeySequence(Qt::ALT | Qt::Key_End), [this]() { gotoLastDiff(); });
	toolbar->addSeparator();
	m_actCopyFromLeft = addToolAction(lm::Icon::CopyRight, QT_TR_NOOP("Copy to Right"),
		QKeySequence(Qt::ALT | Qt::Key_Right), [this]() { copyToRight(); });
	m_actCopyFromRight = addToolAction(lm::Icon::CopyLeft, QT_TR_NOOP("Copy to Left"),
		QKeySequence(Qt::ALT | Qt::Key_Left),
		[this]() { copyToLeft(); });
	// WinMerge's copy-and-advance buttons (ID_L2RNEXT, ID_R2LNEXT in
	// ToolbarButtons.cpp), between the copies and the copy-alls
	toolbar->addSeparator();
	addToolAction(lm::Icon::CopyRightNext, QT_TR_NOOP("Copy to Right and Advance"),
		QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Right), [this]() { copyToRight(true); });
	addToolAction(lm::Icon::CopyLeftNext, QT_TR_NOOP("Copy to Left and Advance"),
		QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Left), [this]() { copyToLeft(true); });
	toolbar->addSeparator();
	addToolAction(lm::Icon::CopyAllRight, QT_TR_NOOP("Copy All to Right"),
		QKeySequence(), [this]() { copyAllToRight(); });
	addToolAction(lm::Icon::CopyAllLeft, QT_TR_NOOP("Copy All to Left"),
		QKeySequence(), [this]() { copyAllToLeft(); });
	// WinMerge's ID_AUTO_MERGE, in its 3-way toolbars only
	m_autoMergeSeparator = toolbar->addSeparator();
	m_actAutoMerge = addToolAction(lm::Icon::AutoMerge, QT_TR_NOOP("Auto Merge"),
		QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_M), [this]() { autoMergeActive(); });
	m_autoMergeSeparator->setVisible(false);
	m_actAutoMerge->setVisible(false);
	toolbar->addSeparator();
	addToolAction(lm::Icon::Undo, QT_TR_NOOP("Undo"), QKeySequence(QKeySequence::Undo),
		[this]() { undoActive(); });
	addToolAction(lm::Icon::Redo, QT_TR_NOOP("Redo"),
		QKeySequence(QKeySequence::Redo), [this]() { redoActive(); });
	toolbar->addSeparator();
	addToolAction(lm::Icon::Swap, QT_TR_NOOP("Swap Panes"), QKeySequence(),
		[this]() { swapSides(); });
	addToolAction(lm::Icon::Refresh, QT_TR_NOOP("Recompare"), QKeySequence(Qt::Key_F5),
		[this]() { refreshByUser(); });
	m_actSave = addToolAction(lm::Icon::Save, QT_TR_NOOP("Save"),
		QKeySequence(QKeySequence::Save),
		[this]() { QString error; saveModified(&error); });
	m_actSave->setEnabled(false);
	toolbar->addSeparator();
	m_actDiffPane = addToolAction(lm::Icon::DiffPane, QT_TR_NOOP("Diff Pane"),
		QKeySequence(), [this]() {});
	m_actDiffPane->setCheckable(true);
	m_actDiffPane->setChecked(
		QSettings().value(QStringLiteral("FileCompare/DiffPane"), true).toBool());
	connect(m_actDiffPane, &QAction::toggled, this, [this](bool on) {
		QSettings().setValue(QStringLiteral("FileCompare/DiffPane"), on);
		m_diffPaneWidget->setVisible(on);
		updateDiffPane();
	});
	addToolAction(lm::Icon::Find, QT_TR_NOOP("Find"), QKeySequence(QKeySequence::Find),
		[this]() { showFind(); });
	addToolAction(lm::Icon::Options, QT_TR_NOOP("Comparison Options"), QKeySequence(),
		[this]() { emit optionsRequested(); });
	layout->addWidget(toolbar);
	connect(lm::UiTranslations::instance(), &lm::UiTranslations::languageChanged, this, [this]() {
		for (int side = 0; side < m_paneCount; ++side)
		{
			Side &s = m_sides[side];
			if (s.untitledCaption)
				s.caption = untitledCaption(side);
			updateHeader(side);
			updatePaneStatus(side);
			updateSyntaxLabel(side);
			updateEncodingLabels(side);
		}
		updateStatus();
	});

	auto *panes = new QHBoxLayout;
	panes->setContentsMargins(0, 0, 0, 0);
	panes->setSpacing(1);

	m_locationPane = new LocationPane(this);
	panes->addWidget(m_locationPane);
	// upstream's location pane: the cursor to a line (GotoLocation), the
	// panes to a line (its press and drag), the wheel to the active pane,
	// and its menu
	connect(m_locationPane, &LocationPane::gotoRequested, this,
		[this](int line, int side, bool moveAnchor) {
			if (side < m_paneCount)
				gotoLine(viewOfScrollRow(line), false, side, moveAnchor);
		});
	connect(m_locationPane, &LocationPane::centerRequested, this,
		&FileCompareView::centerShownLine);
	connect(m_locationPane, &LocationPane::wheelTurned, this, [this](QWheelEvent *event) {
		QWidget *target = m_panes[m_activePane]->viewport();
		const QPointF at(target->width() / 2.0, target->height() / 2.0);
		QWheelEvent forwarded(at, target->mapToGlobal(at), event->pixelDelta(),
			event->angleDelta(), event->buttons(), event->modifiers(), event->phase(),
			event->inverted());
		QApplication::sendEvent(target, &forwarded);
	});
	connect(m_locationPane, &LocationPane::contextMenuRequested, this,
		&FileCompareView::showLocationMenu);

	const QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
	for (int i = 0; i < 3; ++i)
	{
		auto *column = new QVBoxLayout;
		column->setContentsMargins(0, 0, 0, 0);
		column->setSpacing(0);

		// upstream's path bar (CEditorFilePathBar) over each pane
		m_headers[i] = new FilepathEdit(this);
		column->addWidget(m_headers[i]);
		connect(m_headers[i], &FilepathEdit::focusedIn, this, [this, i]() {
			m_activePane = i;
			updateHeaderStyles();
		});
		connect(m_headers[i], &FilepathEdit::captionChanged, this, [this, i](const QString &text) {
			// SetDescription and UpdateHeaderPath
			setSideDescription(i, text);
			m_panes[i]->setFocus();
			emit pathsChanged();
		});
		connect(m_headers[i], &FilepathEdit::fileSelected, this,
			[this, i](const QString &path, const QString &description) {
				if (!changeFile(i, path, description))
					return;
				m_panes[i]->setFocus();
				// the clipboard's file is not a recent one
				if (description.isEmpty())
					NewComparisonView::rememberPaths({ path });
			});
		connect(m_headers[i], &FilepathEdit::editEnded, this, [this, i]() { m_panes[i]->setFocus(); });

		m_panes[i] = new DiffTextEdit(this);
		m_panes[i]->setLineWrapMode(QPlainTextEdit::NoWrap);
		m_panes[i]->setFont(mono);
		column->addWidget(m_panes[i], 1);

		auto *statusRow = new QHBoxLayout;
		statusRow->setContentsMargins(0, 0, 0, 0);
		statusRow->setSpacing(0);
		m_posLabels[i] = new QLabel(this);
		m_posLabels[i]->setContentsMargins(6, 1, 6, 1);
		// WinMerge's syntax column (COLUMN_SYNTAX): a click shows the types
		m_syntaxLabels[i] = new ClickableLabel(this, [this, i](const QPoint &globalPos) {
			showSyntaxTypeMenu(i, globalPos);
		});
		m_syntaxLabels[i]->setObjectName(QStringLiteral("syntaxLabel%1").arg(i));
		m_syntaxLabels[i]->setContentsMargins(6, 1, 6, 1);
		m_encLabels[i] = new QLabel(this);
		m_encLabels[i]->setContentsMargins(6, 1, 6, 1);
		m_eolLabels[i] = new ClickableLabel(this, [this, i](const QPoint &globalPos) {
			QMenu menu(this);
			buildConvertEolMenu(&menu, i);
			DiffTextEdit::presentMenu(&menu, globalPos);
		});
		m_eolLabels[i]->setContentsMargins(0, 1, 6, 1);
		statusRow->addWidget(m_posLabels[i], 1);
		statusRow->addWidget(m_syntaxLabels[i]);
		statusRow->addWidget(m_encLabels[i]);
		statusRow->addWidget(m_eolLabels[i]);
		column->addLayout(statusRow);

		panes->addLayout(column, 1);

		// a pane that scrolled, through its scroll bar or by itself; up
		// to Qt 6.5.0 (Debian 12's 6.4, in the AppImage) a QPlainTextEdit
		// sets its own scroll bar with the bar's signals blocked whenever
		// it scrolls by itself (centerCursor, the cursor keys, Find, a
		// click on the bar's track), and only updateRequest, with the
		// distance in dy, tells of those scrolls
		connect(m_panes[i]->verticalScrollBar(), &QScrollBar::valueChanged,
			this, [this, i]() { paneScrolled(i); });
		connect(m_panes[i], &QPlainTextEdit::updateRequest,
			this, [this, i](const QRect &, int dy) {
				if (dy != 0)
					paneScrolled(i);
			});
		connect(m_panes[i]->horizontalScrollBar(), &QScrollBar::valueChanged,
			this, [this, i](int value) { syncHScroll(i, value); });
		connect(m_panes[i], &QPlainTextEdit::cursorPositionChanged,
			this, [this, i]() { updatePaneStatus(i); });
		// double-clicking inside a difference selects it as current,
		// like WinMerge's OnLButtonDblClk
		m_panes[i]->setDoubleClickHook(
			[this](int viewLine) { selectDiffAtViewLine(viewLine); });
		// and a click outside it leaves none current, like OnLButtonUp
		m_panes[i]->setMouseReleaseHook(
			[this, i]() { deselectDiffIfCursorNotInCurrentDiff(i); });
		// a file dropped on a pane opens there (CMergeEditView::OnDropFiles)
		m_panes[i]->setFileDropHook(
			[this, i](const QString &path) { changeFile(i, path, QString()); });
		m_panes[i]->setContextMenuHook(
			[this, i](QMenu *menu) { buildPaneMenu(i, menu); });
		// the tabs of the Editor page (CMergeEditView::DocumentsLoaded,
		// RefreshOptions)
		m_panes[i]->setTabSize(lm::tabSize());
		m_panes[i]->setInsertTabs(lm::insertTabs());
		// the auto-indent by the flags of the pane's syntax type
		// (CCrystalEditView::DoSetTextType, GetFlags), plain text's with
		// "Highlight syntax" off; the brackets' rules unless LibreMerge's
		// own option turns them off
		m_panes[i]->setIndentRulesHook([this, i]() {
			const LangServices::TextDefinition *def = LangServices::GetTextType(
				static_cast<LangServices::LanguageId>(syntaxType(i)));
			const unsigned flags = def != nullptr ? def->flags : SRCOPT_AUTOINDENT;
			const bool brackets = lm::autoIndentBrackets();
			DiffTextEdit::IndentRules rules;
			rules.autoIndent = (flags & SRCOPT_AUTOINDENT) != 0;
			rules.braceAnsi = brackets && (flags & SRCOPT_BRACEANSI) != 0;
			rules.braceGnu = brackets && (flags & SRCOPT_BRACEGNU) != 0;
			return rules;
		});
		// debug spy: LM_DEBUG_EDITS=1 prints every real document edit
		if (qEnvironmentVariableIsSet("LM_DEBUG_EDITS"))
			connect(m_panes[i]->document(), &QTextDocument::contentsChange,
				this, [this, i](int position, int removed, int added) {
					QTextCursor probe(m_panes[i]->document());
					probe.setPosition(qMax(0, position));
					probe.setPosition(qMin(position + added,
						m_panes[i]->document()->characterCount() - 1),
						QTextCursor::KeepAnchor);
					fprintf(stderr,
						"[edit] pane=%d pos=%d removed=%d added=%d text=%s\n",
						i, position, removed, added,
						qPrintable(probe.selectedText()));
				});
		// WinMerge's OnEditOperation: an edit of the user's, every one and
		// not only the first after a save, leaves the differences out of
		// date (SetEditedAfterRescan). The comparison's own edits are made
		// while syncing; a change of formats alone (the highlighting's)
		// moves neither the text's length nor the undo stack
		m_undoSteps[i] = m_panes[i]->document()->availableUndoSteps();
		connect(m_panes[i]->document(), &QTextDocument::contentsChange,
			this, [this, i](int, int removed, int added) {
				const int steps = m_panes[i]->document()->availableUndoSteps();
				const bool undoMoved = steps != m_undoSteps[i];
				m_undoSteps[i] = steps;
				if (m_syncing || (removed == added && !undoMoved))
					return;
				userEdited(m_panes[i]->inTextDrop());
			});
		// Wrap Lines: the blank rows that keep the panes aligned, worked
		// out again when a pane's text or width changes (a change of the
		// highlighting's formats alone leaves the rows as they are)
		connect(m_panes[i]->document(), &QTextDocument::contentsChange,
			this, [this](int, int removed, int added) {
				if (removed != added)
					scheduleWrapPadding();
			});
		// (once for the panes that change size together)
		connect(m_panes[i], &DiffTextEdit::resized, this, [this]() { scheduleWrapPadding(); });
		// QTextDocument's own modified tracking ignores syntax-highlight
		// format changes, unlike contentsChange
		connect(m_panes[i]->document(), &QTextDocument::modificationChanged,
			this, [this, i](bool modified) {
				if (m_syncing)
					return;
				if (modified)
					m_diffStale = true;
				setSideModified(i, modified);
			});
		// undo is unified across the panes: remember which document each
		// edit landed on (and where), so Cmd+Z after a merge undoes the
		// merge even though the focus stayed on the other pane
		connect(m_panes[i]->document(), &QTextDocument::undoCommandAdded,
			this, [this, i]() {
				UndoRef ref;
				ref.side = i;
				ref.viewLine = m_panes[i]->textCursor().blockNumber();
				ref.alignment = m_recordingAlignment;
				m_undoOrder.append(ref);
				m_redoOrder.clear();
			});
	}
	// each pane's Find and Replace (upstream's views have their own)
	for (int i = 0; i < 3; ++i)
	{
		PaneSearch::Context context;
		context.eol = [this, i]() { return m_sides[i].eol; };
		context.editable = [this, i]() { return !m_readOnly[i]; };
		context.shownLine = [this](int viewLine) { return scrollRowOfView(viewLine); };
		m_search[i] = new PaneSearch(m_panes[i], std::move(context), this);
	}

	// the marker's height is the lines that fit in the first pane
	connect(m_panes[0], &DiffTextEdit::resized,
		this, [this]() { updateLocationViewport(); });

	// WinMerge's diff pane: the current difference's content, one row per
	// file, in a resizable bottom panel
	auto *panesWidget = new QWidget(this);
	panesWidget->setLayout(panes);
	m_diffPaneWidget = new QWidget(this);
	auto *diffPaneLayout = new QVBoxLayout(m_diffPaneWidget);
	diffPaneLayout->setContentsMargins(0, 1, 0, 0);
	diffPaneLayout->setSpacing(1);
	QFont diffPaneFont = mono;
	diffPaneFont.setPointSizeF(qMax(9.0, mono.pointSizeF() - 1));
	for (int i = 0; i < 3; ++i)
	{
		auto *edit = new QPlainTextEdit(m_diffPaneWidget);
		edit->setReadOnly(true);
		edit->setLineWrapMode(QPlainTextEdit::NoWrap);
		edit->setFont(diffPaneFont);
		edit->setMinimumHeight(24);
		m_diffPaneEdits[i] = edit;
		diffPaneLayout->addWidget(edit);
	}
	applyDiffPaneTabStops();
	auto *splitter = new QSplitter(Qt::Vertical, this);
	splitter->addWidget(panesWidget);
	splitter->addWidget(m_diffPaneWidget);
	splitter->setStretchFactor(0, 1);
	splitter->setStretchFactor(1, 0);
	splitter->setCollapsible(0, false);
	splitter->setSizes({ 560, 140 });
	m_diffPaneWidget->setVisible(m_actDiffPane->isChecked());
	layout->addWidget(splitter, 1);

	// highlight the header of the pane that owns the focus, like WinMerge
	connect(qApp, &QApplication::focusChanged, this,
		[this](QWidget *, QWidget *now) {
			for (int i = 0; i < m_paneCount; ++i)
				if (now == m_panes[i])
				{
					m_activePane = i;
					updateHeaderStyles();
				}
		});
	updateHeaderStyles();

	FilepathEdit::addEditPathShortcut(this, [this]() { editActivePanePath(); });

	m_status = new QLabel(this);
	m_status->setContentsMargins(6, 3, 6, 3);
	layout->addWidget(m_status);

	applyTheme();
	connect(lm::Theme::instance(), &lm::Theme::changed,
		this, [this]() { applyTheme(); });
	refreshViewOptions();

	const qreal savedSize = QSettings()
		.value(QStringLiteral("FileCompare/FontPointSize")).toReal();
	if (savedSize > 0)
		applyZoom(savedSize);
}

/** The diff pane's tab stops, those of the pane each of its lines comes
    from (upstream's views of a file share its buffer's tab size). */
void FileCompareView::applyDiffPaneTabStops()
{
	for (int i = 0; i < 3; ++i)
		m_diffPaneEdits[i]->setTabStopDistance(m_panes[i]->tabSize()
			* QFontMetricsF(m_diffPaneEdits[i]->font()).horizontalAdvance(QLatin1Char(' ')));
}

void FileCompareView::refreshEditorOptions()
{
	for (int i = 0; i < 3; ++i)
	{
		m_panes[i]->setInsertTabs(lm::insertTabs());
		m_panes[i]->setTabSize(lm::tabSize());
	}
	applyDiffPaneTabStops();
	for (int i = 0; i < m_paneCount; ++i)
		updatePaneStatus(i);
}

/** Set the comparison text size on the panes, gutters, tab stops and
    the diff pane (which stays one point smaller). */
void FileCompareView::applyZoom(qreal pointSize)
{
	pointSize = qBound<qreal>(6.0, pointSize, 36.0);
	for (int i = 0; i < 3; ++i)
	{
		QFont font = m_panes[i]->font();
		font.setPointSizeF(pointSize);
		m_panes[i]->setFont(font);
		font.setPointSizeF(qMax<qreal>(6.0, pointSize - 1));
		m_diffPaneEdits[i]->setFont(font);
	}
	applyDiffPaneTabStops();
	// another text size, other lines in the view
	updateLocationViewport();
	QSettings().setValue(QStringLiteral("FileCompare/FontPointSize"), pointSize);
}

void FileCompareView::zoomIn()
{
	applyZoom(m_panes[0]->font().pointSizeF() + 1);
}

void FileCompareView::zoomOut()
{
	applyZoom(m_panes[0]->font().pointSizeF() - 1);
}

void FileCompareView::zoomReset()
{
	applyZoom(QFontDatabase::systemFont(QFontDatabase::FixedFont).pointSizeF());
}

bool FileCompareView::compare(const QStringList &paths, QString *error)
{
	if (paths.size() != 2 && paths.size() != 3)
	{
		if (error != nullptr)
			*error = tr("expected 2 or 3 files");
		return false;
	}
	m_paneCount = paths.size();
	m_locationPane->setPaneCount(m_paneCount);
	m_autoMergeSeparator->setVisible(m_paneCount == 3);
	m_actAutoMerge->setVisible(m_paneCount == 3);
	for (int i = 0; i < 3; ++i)
	{
		const bool visible = i < m_paneCount;
		m_headers[i]->setVisible(visible);
		m_panes[i]->setVisible(visible);
		m_posLabels[i]->setVisible(visible);
		m_syntaxLabels[i]->setVisible(visible);
		m_encLabels[i]->setVisible(visible);
		m_eolLabels[i]->setVisible(visible);
		m_diffPaneEdits[i]->setVisible(visible);
	}
	// in 3-way the copy commands are relative to the active pane
	// (WinMerge's MenuIDtoXY), so the captions stay "Copy to Right/Left"

	for (int i = 0; i < m_paneCount; ++i)
	{
		// an empty path is an untitled pane, as upstream opens the side an
		// item of a folder comparison is not on
		if (paths.at(i).isEmpty())
		{
			startUntitled(i);
			m_panes[i]->setReadOnly(m_readOnly[i]);
			continue;
		}
		if (!loadSide(i, paths.at(i), error))
			return false;
		m_panes[i]->setReadOnly(m_readOnly[i]);
	}
	// OpenDocs: the types the extensions give (SetTextTypesByFileType)
	for (int i = 0; i < m_paneCount; ++i)
	{
		m_syntaxManual[i] = kAutoSyntax;
		rebuildHighlighter(i);
	}
	suggestIgnoreEol();
	if (!runDiff(error))
		return false;
	// like WinMerge, open with no difference selected
	setCurrentDiff(-1);
	applyHighlights();
	updateStatus();
	updateHeaderStyles();
	// the initial ghost alignment is part of opening, not undoable
	resetUndoHistory();
	return true;
}

void FileCompareView::startBlank()
{
	m_paneCount = 2;
	m_locationPane->setPaneCount(m_paneCount);
	m_autoMergeSeparator->setVisible(false);
	m_actAutoMerge->setVisible(false);
	for (int i = 0; i < 3; ++i)
	{
		const bool visible = i < m_paneCount;
		m_headers[i]->setVisible(visible);
		m_panes[i]->setVisible(visible);
		m_posLabels[i]->setVisible(visible);
		m_syntaxLabels[i]->setVisible(visible);
		m_encLabels[i]->setVisible(visible);
		m_eolLabels[i]->setVisible(visible);
		m_diffPaneEdits[i]->setVisible(visible);
	}

	// like upstream's DoFileNew: empty untitled buffers, default encoding
	for (int side = 0; side < m_paneCount; ++side)
	{
		startUntitled(side);
		m_panes[side]->setReadOnly(false);
	}

	QString error;
	runDiff(&error);
	setCurrentDiff(-1);
	applyHighlights();
	updateStatus();
	updateHeaderStyles();
	resetUndoHistory();
}

QString FileCompareView::untitledCaption(int side) const
{
	return side == 0 ? tr("Untitled Left")
		: (side == 1 && m_paneCount == 3) ? tr("Untitled Middle") : tr("Untitled Right");
}

/** An empty untitled pane in the default encoding (upstream's
    BUFFERTYPE::UNNAMED with its "Untitled" description). */
void FileCompareView::startUntitled(int side)
{
	Side &s = m_sides[side];
	s = Side();
	s.untitledCaption = true;
	s.caption = untitledCaption(side);
	s.unicoding = ucr::UTF8;
	s.codepage = 65001;
	// upstream's InitNew: one line, without a line ending
	s.hadFinalEol = false;
	m_syncing = true;
	m_panes[side]->setPlainText(QString());
	m_panes[side]->document()->setModified(false);
	m_syncing = false;
	m_highlighters[side].reset();
	updateHeader(side);
	updateEncodingLabels(side);
	updatePaneStatus(side);
}

QList<int> FileCompareView::diffLinesForTest() const
{
	QList<int> lines;
	for (const Block &block : m_blocks)
		if (!block.trivial && !block.resolved)
			for (int line = block.viewBegin; line <= block.viewEnd; ++line)
				lines.append(line);
	return lines;
}

QString FileCompareView::tabTitle() const
{
	QStringList names;
	for (int side = 0; side < m_paneCount; ++side)
	{
		const Side &s = m_sides[side];
		names.append(s.path.isEmpty() || s.described
			? (s.caption.isEmpty() ? tr("Untitled") : s.caption)
			: QFileInfo(s.path).fileName());
	}
	return names.join(QString::fromUtf8(" \xE2\x86\x94 "));
}

void FileCompareView::setSideDescription(int side, const QString &description)
{
	if (side < 0 || side >= m_paneCount)
		return;
	m_sides[side].described = true;
	setSideCaption(side, description);
}

QString FileCompareView::sideDescription(int side) const
{
	if (side < 0 || side >= m_paneCount || !m_sides[side].described)
		return QString();
	return m_sides[side].caption;
}

/** Whether loadSide would take the file: it opens, and it is text. */
bool FileCompareView::canLoad(const QString &path, QString *error)
{
	// binary files go to the binary comparison: silently comparing them
	// as text ends with a misleading "files are identical"
	QFile probe(path);
	if (!probe.open(QIODevice::ReadOnly))
	{
		if (error != nullptr)
			*error = tr("cannot open %1").arg(path);
		return false;
	}
	probe.close();
	if (lm::looksBinary(path))
	{
		if (error != nullptr)
			*error = tr("%1 appears to be a binary file: open the files again "
				"to compare them in a binary comparison.").arg(path);
		return false;
	}
	return true;
}

bool FileCompareView::loadSide(int side, const QString &path, QString *error)
{
	if (!canLoad(path, error))
		return false;

	// taken before the content: a change made while reading shows later
	const lm::FileStamp stamp = lm::fileStamp(path);
	UniMemFile file;
	if (!file.OpenReadOnly(path.toStdString()))
	{
		if (error != nullptr)
			*error = tr("cannot open %1").arg(path);
		return false;
	}
	file.ReadBom();
	// FileLocationGuessEncodings and LoadFromFile: a file without a BOM
	// reads in the codepage guessed for it (valid UTF-8 as UTF-8, the
	// others in the default codepage unless detected otherwise)
	if (file.GetUnicoding() == ucr::NONE)
		file.SetCodepage(codepage_detect::Guess(path.toStdString(),
			lm::codepageDetection()).m_codepage);

	Side &s = m_sides[side];
	s.path = path;
	s.stamp = stamp;
	s.eolConversions = 0;
	s.unicoding = file.GetUnicoding();
	s.codepage = file.GetCodepage();
	s.bom = file.HasBom();

	QStringList lines;
	QStringList eols;
	int crlf = 0, lf = 0, cr = 0;
	String line, eol;
	bool lossy = false;
	bool lastHadEol = true;
	while (file.ReadString(line, eol, &lossy))
	{
		lines.append(QString::fromUtf8(line.data(), static_cast<int>(line.size())));
		eols.append(QString::fromStdString(eol));
		if (eol == "\r\n") ++crlf;
		else if (eol == "\n") ++lf;
		else if (eol == "\r") ++cr;
		lastHadEol = !eol.empty();
	}
	file.Close();

	s.hadFinalEol = lines.isEmpty() ? false : lastHadEol;
	s.mixedEol = (crlf > 0) + (lf > 0) + (cr > 0) > 1;
	if (crlf >= lf && crlf >= cr && crlf > 0)
		s.eol = QStringLiteral("\r\n");
	else if (cr > lf)
		s.eol = QStringLiteral("\r");
	else
		s.eol = QStringLiteral("\n");

	m_syncing = true;
	QTextDocument *doc = m_panes[side]->document();
	m_panes[side]->setPlainText(lines.join(QChar('\n')));
	if (s.mixedEol)
	{
		// the lines that end otherwise than most keep their ending, as
		// opening goes: outside the undo history
		doc->setUndoRedoEnabled(false);
		QTextCursor cursor(doc);
		QTextBlock block = doc->begin();
		for (int i = 0; i < eols.size() && block.isValid(); ++i, block = block.next())
		{
			if (eols.at(i).isEmpty() || eols.at(i) == s.eol)
				continue;
			QTextBlockFormat format = block.blockFormat();
			format.setProperty(kEolProperty, eols.at(i));
			cursor.setPosition(block.position());
			cursor.setBlockFormat(format);
		}
		doc->setUndoRedoEnabled(true);
	}
	doc->setModified(false);
	m_undoSteps[side] = doc->availableUndoSteps();
	m_syncing = false;
	s.modified = false;

	updateHeader(side);
	updateEncodingLabels(side);
	updatePaneStatus(side);
	return true;
}

/** Upstream asks before it compares, with neither "Ignore carriage return
    differences" nor "Preserve original EOL" on, when the files end their
    lines in different ways (CRLFSTYLE, mixed endings being one of them):
    every line would differ. Yes treats every line ending as the same in
    this comparison, and from then on, the option set, when the answer is
    kept. */
void FileCompareView::suggestIgnoreEol()
{
	if (m_ignoreEol || lm::currentDiffOptions().bIgnoreEol || lm::allowMixedEol())
		return;
	const auto style = [this](int side) {
		return m_sides[side].mixedEol ? QStringLiteral("mixed") : m_sides[side].eol;
	};
	bool differ = false;
	for (int side = 1; side < m_paneCount; ++side)
		differ = differ || style(side) != style(0);
	bool remembered = false;
	if (!differ || !lm::askSuggestIgnoreEol(this, &remembered))
		return;
	m_ignoreEol = true;
	if (remembered)
		if (COptionsMgr *mgr = GetOptionsMgr())
			mgr->SaveOption(OPT_CMP_IGNORE_EOL, true);
}

bool FileCompareView::perLineEol(int side) const
{
	return m_sides[side].mixedEol || lm::allowMixedEol();
}

QString FileCompareView::lineEol(int side, const QTextBlock &block) const
{
	const Side &s = m_sides[side];
	if (perLineEol(side))
	{
		const QTextBlockFormat format = block.blockFormat();
		const QVariant eol = format.property(kEolProperty);
		if (eol.isValid() && format.intProperty(kEolConversionProperty) == s.eolConversions)
			return eol.toString();
	}
	return s.eol;
}

void FileCompareView::setBlockEol(QTextBlockFormat &format, int side, const QString &eol) const
{
	const Side &s = m_sides[side];
	if (eol.isEmpty() || eol == s.eol)
	{
		format.clearProperty(kEolProperty);
		format.clearProperty(kEolConversionProperty);
		return;
	}
	format.setProperty(kEolProperty, eol);
	format.setProperty(kEolConversionProperty, s.eolConversions);
}

/** CCrystalTextView's glyphs for a line's ending: one for all, or, where
    lines keep their own, one for each kind (SetViewEols' bDistinguishEols);
    none on a ghost line, nor after a last line without one. */
QString FileCompareView::eolGlyph(int side, const QTextBlock &block) const
{
	if (isGhostBlock(block))
		return QString();
	if (!m_sides[side].hadFinalEol)
	{
		QTextBlock next = block.next();
		while (next.isValid() && isGhostBlock(next))
			next = next.next();
		if (!next.isValid())
			return QString();
	}
	if (perLineEol(side))
	{
		const QString eol = lineEol(side, block);
		if (eol == QStringLiteral("\r"))
			return QString(QChar(0xA7));
		if (eol == QStringLiteral("\n"))
			return QString(QChar(0xB6));
	}
	return QString(QChar(0xA4));
}

/** GetTextBufferEol for the markers: a line's own break, none on a ghost
    line, which upstream's buffer gives none. */
QString FileCompareView::markerEol(int side, const QTextBlock &block) const
{
	return isGhostBlock(block) ? QString() : lineEol(side, block);
}

QString FileCompareView::eolGlyphForTest(int side, int viewLine) const
{
	return eolGlyph(side, m_panes[side]->document()->findBlockByNumber(viewLine));
}

void FileCompareView::refreshViewOptions()
{
	COptionsMgr *mgr = GetOptionsMgr();
	const bool whitespace = mgr != nullptr && mgr->GetBool(OPT_VIEW_WHITESPACE);
	const bool eols = mgr != nullptr && mgr->GetBool(OPT_VIEW_EOL);
	for (int side = 0; side < 3; ++side)
	{
		m_panes[side]->setViewWhitespace(whitespace);
		if (eols)
			m_panes[side]->setEolGlyphs(
				[this, side](const QTextBlock &block) { return eolGlyph(side, block); });
		else
			m_panes[side]->setEolGlyphs({});
		m_panes[side]->setLineEols(
			[this, side](const QTextBlock &block) { return markerEol(side, block); });
		// the diff pane shows them too, in Qt's own glyphs
		QTextOption option = m_diffPaneEdits[side]->document()->defaultTextOption();
		QTextOption::Flags flags = option.flags();
		flags.setFlag(QTextOption::ShowTabsAndSpaces, whitespace);
		flags.setFlag(QTextOption::ShowLineAndParagraphSeparators, eols);
		option.setFlags(flags);
		m_diffPaneEdits[side]->document()->setDefaultTextOption(option);
	}
	// Wrap Lines (CMergeEditView::SetWordWrapping): every pane of the
	// window, its lines as tall as on the side where they wrap the most
	const bool wrap = mgr != nullptr && mgr->GetBool(OPT_WORDWRAP);
	if (wrap != m_wrapLines)
	{
		m_wrapLines = wrap;
		const int top = m_panes[m_activePane]->verticalScrollBar()->value();
		for (int side = 0; side < 3; ++side)
			m_panes[side]->setWrapLines(wrap);
		updateWrapPadding();
		if (!wrap)
		{
			m_rowBefore.clear();
			syncScroll(m_activePane, top);
			updateLocationBands();
		}
	}
}

void FileCompareView::scheduleWrapPadding()
{
	if (!m_wrapLines || m_wrapPending)
		return;
	m_wrapPending = true;
	QTimer::singleShot(0, this, [this]() {
		m_wrapPending = false;
		updateWrapPadding();
	});
}

void FileCompareView::updateWrapPadding()
{
	if (!m_wrapLines)
		return;
	// CMergeEditView::GetEmptySubLines: each view line takes, on every
	// side, the rows it takes where it wraps the most; the other sides get
	// blank rows under it
	QTextBlock blocks[3];
	QList<int> rows[3];
	for (int side = 0; side < m_paneCount; ++side)
		blocks[side] = m_panes[side]->document()->begin();
	m_rowBefore.assign(1, 0);
	for (;;)
	{
		bool any = false;
		int natural[3] = {};
		int most = 0;
		for (int side = 0; side < m_paneCount; ++side)
		{
			if (!blocks[side].isValid())
				continue;
			any = true;
			natural[side] = blocks[side].isVisible()
				? m_panes[side]->naturalRows(blocks[side]) : 0;
			most = qMax(most, natural[side]);
		}
		if (!any)
			break;
		for (int side = 0; side < m_paneCount; ++side)
		{
			if (!blocks[side].isValid())
				continue;
			rows[side].append(blocks[side].isVisible() ? most - natural[side] : 0);
			blocks[side] = blocks[side].next();
		}
		m_rowBefore.push_back(m_rowBefore.back() + most);
	}
	const int top = m_panes[m_activePane]->verticalScrollBar()->value();
	for (int side = 0; side < m_paneCount; ++side)
		m_panes[side]->setPaddingRows(rows[side]);
	m_panes[m_activePane]->verticalScrollBar()->setValue(top);
	syncScroll(m_activePane, m_panes[m_activePane]->verticalScrollBar()->value());
	// the location pane counts the rows
	updateLocationBands();
}

void FileCompareView::updateEncodingLabels(int side)
{
	const Side &s = m_sides[side];
	m_encLabels[side]->setText(encodingName(s.unicoding, s.codepage, s.bom));
	m_eolLabels[side]->setText(eolName(s.eol, s.mixedEol));
}

void FileCompareView::convertLineEndings(int side, const QString &eol)
{
	if (side < 0 || side >= m_paneCount)
		return;
	// CCrystalTextBuffer::applyEOLMode: a change only where a line that has
	// an ending has another
	QTextDocument *doc = m_panes[side]->document();
	bool changed = false;
	for (QTextBlock block = doc->begin(); block.isValid() && !changed; block = block.next())
		changed = !eolGlyph(side, block).isEmpty() && lineEol(side, block) != eol;
	Side &s = m_sides[side];
	s.eol = eol;
	s.mixedEol = false;
	++s.eolConversions;
	updateEncodingLabels(side);
	if (!changed)
		return;
	// modified for good: an undo back to the last save does not undo this.
	// (Only a change to true forgets that state, hence the round trip)
	m_syncing = true;
	doc->setModified(false);
	doc->setModified(true);
	m_syncing = false;
	setSideModified(side, true);
	rescan();
}

void FileCompareView::buildConvertEolMenu(QMenu *menu, int side)
{
	if (side < 0 || side >= m_paneCount)
		side = m_activePane;
	const Side &s = m_sides[side];
	const auto add = [&](const QString &text, const char *name, const QString &eol) {
		QAction *action = menu->addAction(text);
		action->setObjectName(QLatin1String(name));
		// OnUpdateConvertEolTo: the file's one marked, unless lines keep
		// their own; another not for a pane that cannot be edited
		const bool current = !perLineEol(side) && eol == s.eol;
		action->setCheckable(true);
		action->setChecked(current);
		action->setEnabled(current || !m_readOnly[side]);
		connect(action, &QAction::triggered, this,
			[this, side, eol]() { convertLineEndings(side, eol); });
	};
	add(tr("&Windows (CRLF)"), "eolToWindows", QStringLiteral("\r\n"));
	add(tr("&Unix (LF)"), "eolToUnix", QStringLiteral("\n"));
	add(tr("&Mac (CR)"), "eolToMac", QStringLiteral("\r"));
}

QString FileCompareView::highlightPath(const QString &path) const
{
	return m_fileExt.isEmpty() ? path : QStringLiteral("file") + m_fileExt;
}

void FileCompareView::setFileExtension(const QString &extension)
{
	m_fileExt = extension;
	refreshSyntaxHighlighting();
	recompare();
}

void FileCompareView::focusActivePane()
{
	m_panes[m_activePane]->setFocus();
}

void FileCompareView::moveOnLoad(int pane, int line, int character)
{
	if (pane < 0 || pane >= m_paneCount)
		pane = m_activePane;
	if (line < 0)
	{
		m_activePane = pane;
		m_panes[pane]->setFocus();
		updateHeaderStyles();
		return;
	}
	gotoLine(line, true, pane, true);
	if (character > 0)
	{
		QTextCursor cursor = m_panes[pane]->textCursor();
		cursor.setPosition(cursor.block().position()
			+ qMin(character, cursor.block().length() - 1));
		m_panes[pane]->setTextCursor(cursor);
	}
}

QString FileCompareView::encodingTextForTest(int side) const
{
	return m_encLabels[side]->text() + QStringLiteral("  ") + m_eolLabels[side]->text();
}

/** The side's real lines (skipping alignment ghosts); optionally also the
    per-view-line ghost flags. */
QStringList FileCompareView::collectRealLines(int side, QList<bool> *ghostFlags,
	QStringList *eols) const
{
	QStringList lines;
	if (eols != nullptr)
		eols->clear();
	for (QTextBlock block = m_panes[side]->document()->begin();
		block.isValid(); block = block.next())
	{
		const bool ghost = isGhostBlock(block);
		if (ghostFlags != nullptr)
			ghostFlags->append(ghost);
		if (ghost)
			continue;
		lines.append(block.text());
		if (eols != nullptr)
			eols->append(lineEol(side, block));
	}
	return lines;
}

bool FileCompareView::runDiff(QString *error, bool countOnly)
{
	// Diff the real pane contents through temp files (the engine's diff
	// core operates on files, like upstream does for edited buffers), in
	// the temp folder of Options > System.
	QTemporaryFile temp[3];
	for (QTemporaryFile &file : temp)
		file.setFileTemplate(lm::tempPath() + QStringLiteral("/lm_XXXXXX"));
	PathContext paths;
	paths.SetSize(m_paneCount);
	for (int i = 0; i < m_paneCount; ++i)
	{
		m_realLines[i] = collectRealLines(i, nullptr, &m_realEols[i]);
		if (!temp[i].open())
		{
			if (error != nullptr)
				*error = tr("cannot create temporary file");
			return false;
		}
		// every line goes with its line ending, as upstream's buffers save
		// themselves for the engine (CDiffTextBuffer::SaveToFile): the
		// file's, or each line's own in a file of mixed endings, and the
		// last line's only when the file ends with one
		const Side &s = m_sides[i];
		QByteArray bytes;
		for (int k = 0; k < m_realLines[i].size(); ++k)
		{
			bytes += m_realLines[i].at(k).toUtf8();
			if (k + 1 < m_realLines[i].size() || s.hadFinalEol)
				bytes += m_realEols[i].at(k).toUtf8();
		}
		temp[i].write(bytes);
		temp[i].flush();
		paths.SetPath(i, temp[i].fileName().toStdString(), false);
	}

	CDiffWrapper wrapper;
	DIFFOPTIONS options = lm::currentDiffOptions();
	if (m_ignoreEol)
		options.bIgnoreEol = true;
	DiffList diffList;
	wrapper.SetCreateDiffList(&diffList);
	wrapper.SetPaths(paths, false);
	wrapper.SetOptions(&options);

	// line filters: diffs whose lines all match an enabled expression
	// become trivial, like WinMerge's Tools > Filters
	if (auto filterList = lm::currentLineFilters())
		wrapper.SetFilterList(filterList);
	// substitution filters: a difference that is only a listed pair
	if (auto substitutions = lm::currentSubstitutionFilters())
		wrapper.SetSubstitutionList(substitutions);
	// "Ignore comment differences" needs the language to tell comments
	// from code: the first pane's, as WinMerge's Rescan takes it, its
	// syntax type, else its extension's (the temp files carry none)
	if (syntaxType(0) != LangServices::SRC_PLAIN)
		wrapper.SetFilterCommentsSourceDef(
			LangServices::GetTextType(static_cast<LangServices::LanguageId>(syntaxType(0))));
	else
		wrapper.SetFilterCommentsSourceDef(
			QFileInfo(highlightPath(m_sides[0].path)).suffix().toLower().toStdString());

	COptionsMgr *mgr = GetOptionsMgr();
	const bool detectMoved = mgr != nullptr
		&& mgr->GetBool(OPT_CMP_MOVED_BLOCKS) && m_paneCount == 2;
	wrapper.SetDetectMovedBlocks(detectMoved);

	if (!wrapper.RunFileDiff())
	{
		if (error != nullptr)
			*error = tr("the diff engine failed");
		return false;
	}
	DIFFSTATUS status;
	wrapper.GetDiffStatus(&status);
	if (status.bBinaries)
	{
		// the text diff bailed out; an empty diff list here would show
		// the misleading "files are identical"
		if (error != nullptr)
			*error = tr("the files could not be compared as text");
		m_status->setText(tr("Binary content \xE2\x80\x94 comparison not supported"));
		return false;
	}
	if (countOnly)
	{
		m_diffCount = 0;
		for (int i = 0; i < diffList.GetSize(); ++i)
		{
			DIFFRANGE dr;
			diffList.GetDiff(i, dr);
			if (dr.op != OP_TRIVIAL)
				++m_diffCount;
		}
		return true;
	}

	// like upstream's FlagMovedLines: remember which real lines belong
	// to moved blocks, per side, and where the first file's went
	for (int side = 0; side < 3; ++side)
		m_movedLines[side].clear();
	m_movedRight.clear();
	if (detectMoved)
	{
		for (int side = 0; side < 2; ++side)
		{
			MovedLines *moved = wrapper.GetMovedLines(side);
			if (moved == nullptr)
				continue;
			const MovedLines::SIDE other = side == 0
				? MovedLines::SIDE::RIGHT : MovedLines::SIDE::LEFT;
			for (int line = 0; line < m_realLines[side].size(); ++line)
			{
				const int there = moved->LineInBlock(line, other);
				if (there == -1)
					continue;
				m_movedLines[side].insert(line);
				if (side == 0)
					m_movedRight.insert(line, there);
			}
		}
	}

	m_blocks.clear();
	m_curWordDiff = CurrentWordDiff();
	m_diffCount = 0;
	for (int i = 0; i < diffList.GetSize(); ++i)
	{
		DIFFRANGE dr;
		diffList.GetDiff(i, dr);
		Block block{};
		for (int side = 0; side < m_paneCount; ++side)
		{
			block.begin[side] = dr.begin[side];
			block.end[side] = dr.end[side];
		}
		block.trivial = (dr.op == OP_TRIVIAL);
		block.op = dr.op;
		if (!block.trivial)
			++m_diffCount;
		m_blocks.push_back(block);
	}
	m_diffStale = false;
	m_lastRescan.start();
	rebuildAlignment();
	computeWordSpans();
	// upstream's Rescan hides the lines right after the buffers are primed
	hideLines();
	return true;
}

/** Pad every diff block with ghost lines so the panes stay aligned
    line-by-line, WinMerge style. Rebuilds the pane documents only when
    the alignment actually changed (a rebuild clears the undo history). */
void FileCompareView::rebuildAlignment()
{
	QStringList newLines[3];
	QList<bool> newFlags[3];
	int realPos[3] = {};
	int viewPos = 0;
	for (int side = 0; side < m_paneCount; ++side)
		m_realToView[side].clear();

	for (Block &block : m_blocks)
	{
		// identical region before this block: every side advances equally
		const int commonLen = qMax(0, block.begin[0] - realPos[0]);
		for (int side = 0; side < m_paneCount; ++side)
		{
			for (int k = 0; k < commonLen && realPos[side] < m_realLines[side].size(); ++k)
			{
				m_realToView[side].push_back(viewPos + k);
				newLines[side].append(m_realLines[side].at(realPos[side]++));
				newFlags[side].append(false);
			}
		}
		viewPos += commonLen;

		int maxLen = 0;
		for (int side = 0; side < m_paneCount; ++side)
			maxLen = qMax(maxLen, block.end[side] - block.begin[side] + 1);
		block.viewBegin = viewPos;
		block.viewEnd = viewPos + maxLen - 1;
		for (int side = 0; side < m_paneCount; ++side)
		{
			const int len = qMax(0, block.end[side] - block.begin[side] + 1);
			for (int k = 0; k < len; ++k)
			{
				m_realToView[side].push_back(viewPos + k);
				newLines[side].append(m_realLines[side].at(realPos[side]++));
				newFlags[side].append(false);
			}
			for (int k = len; k < maxLen; ++k)
			{
				newLines[side].append(QString());
				newFlags[side].append(true);
			}
		}
		viewPos += maxLen;
	}
	// identical tail
	int tailLen = 0;
	for (int side = 0; side < m_paneCount; ++side)
		tailLen = qMax(tailLen, static_cast<int>(m_realLines[side].size()) - realPos[side]);
	for (int side = 0; side < m_paneCount; ++side)
	{
		while (realPos[side] < m_realLines[side].size())
		{
			m_realToView[side].push_back(newLines[side].size());
			newLines[side].append(m_realLines[side].at(realPos[side]++));
			newFlags[side].append(false);
		}
		while (newLines[side].size() < viewPos + tailLen)
		{
			newLines[side].append(QString());
			newFlags[side].append(true);
		}
	}

	for (int side = 0; side < m_paneCount; ++side)
	{
		QTextDocument *doc = m_panes[side]->document();
		QList<bool> oldFlags;
		const QStringList oldLines = collectRealLines(side, &oldFlags);
		Q_UNUSED(oldLines);
		QStringList currentViewLines;
		QList<bool> rawFlags; // user-data presence, for the undo snapshot
		for (QTextBlock b = doc->begin(); b.isValid(); b = b.next())
		{
			currentViewLines.append(b.text());
			rawFlags.append(b.userData() != nullptr);
		}

		const bool changed = currentViewLines != newLines[side]
			|| oldFlags != newFlags[side];
		if (changed)
		{
			const bool wasModified = doc->isModified();
			const int vScroll = m_panes[side]->verticalScrollBar()->value();
			const int hScroll = m_panes[side]->horizontalScrollBar()->value();
			m_syncing = true;
			if (!applyAlignmentEdits(side, currentViewLines, oldFlags,
				rawFlags, newLines[side], newFlags[side]))
			{
				// the real lines diverged from the plan: rebuild the
				// document (this drops the pane's undo history)
				m_panes[side]->setPlainText(newLines[side].join(QChar('\n')));
				m_undoOrder.removeIf(
					[side](const UndoRef &r) { return r.side == side; });
				m_redoOrder.removeIf(
					[side](const UndoRef &r) { return r.side == side; });
			}
			int idx = 0;
			for (QTextBlock b = doc->begin(); b.isValid(); b = b.next(), ++idx)
				b.setUserData(idx < newFlags[side].size() && newFlags[side].at(idx)
					? new GhostBlockData : nullptr);
			doc->setModified(wasModified);
			m_panes[side]->verticalScrollBar()->setValue(vScroll);
			m_panes[side]->horizontalScrollBar()->setValue(hScroll);
			m_syncing = false;
		}

		// gutter numbering: real numbers, blanks on ghosts
		m_lineNumbers[side].clear();
		int realNo = 0;
		for (int v = 0; v < newFlags[side].size(); ++v)
			m_lineNumbers[side].append(newFlags[side].at(v) ? -1 : ++realNo);
		m_panes[side]->setLineNumbers(m_lineNumbers[side]);
		updatePaneStatus(side);
	}
}

/** Rebuild the real<->view maps of one side from the live document (used
    after in-place merges, when the alignment is known to be unchanged). */
void FileCompareView::refreshSideMaps(int side)
{
	m_realToView[side].clear();
	m_lineNumbers[side].clear();
	int view = 0, realNo = 0;
	for (QTextBlock block = m_panes[side]->document()->begin();
		block.isValid(); block = block.next(), ++view)
	{
		if (isGhostBlock(block))
		{
			m_lineNumbers[side].append(-1);
		}
		else
		{
			m_realToView[side].push_back(view);
			m_lineNumbers[side].append(++realNo);
		}
	}
	m_panes[side]->setLineNumbers(m_lineNumbers[side]);
	m_realLines[side] = collectRealLines(side);
}

/** Reshape one pane to a new ghost alignment with minimal cursor edits
    instead of rebuilding the document, so the undo history survives a
    recompare (the real lines are the same sequence by construction;
    only the ghost filler moves). The edits form one undoable command
    tagged as alignment: undo/redo replays it silently around the user's
    own edits, the QTextDocument equivalent of WinMerge's rescan, whose
    ghost operations bypass the undo buffer entirely. Returns false when
    the real lines diverge (the caller falls back to a full rebuild). */
bool FileCompareView::applyAlignmentEdits(int side,
	const QStringList &oldLines, const QList<bool> &oldGhosts,
	const QList<bool> &rawFlags, const QStringList &newLines,
	const QList<bool> &newGhosts)
{
	struct Op
	{
		int oldIndex; // first old view line of the run
		int count;
		bool insert;  // insert `count` ghosts before oldIndex, or
		              // delete the ghost run starting at oldIndex
	};
	std::vector<Op> ops;
	const int oldN = oldLines.size();
	const int newN = newLines.size();
	int i = 0, j = 0;
	while (i < oldN || j < newN)
	{
		const bool oldGhost = i < oldN && oldGhosts.at(i);
		const bool newGhost = j < newN && newGhosts.at(j);
		if (oldGhost && newGhost)
		{
			++i;
			++j;
		}
		else if (oldGhost)
		{
			if (!ops.empty() && !ops.back().insert
				&& ops.back().oldIndex + ops.back().count == i)
				++ops.back().count;
			else
				ops.push_back({ i, 1, false });
			++i;
		}
		else if (newGhost)
		{
			if (!ops.empty() && ops.back().insert
				&& ops.back().oldIndex == i)
				++ops.back().count;
			else
				ops.push_back({ i, 1, true });
			++j;
		}
		else if (i < oldN && j < newN && oldLines.at(i) == newLines.at(j))
		{
			++i;
			++j;
		}
		else
		{
			return false;
		}
	}
	if (ops.empty())
		return true;

	QTextDocument *doc = m_panes[side]->document();
	const int refsBefore = m_undoOrder.size();
	m_recordingAlignment = true;
	QTextCursor cursor(doc);
	cursor.beginEditBlock();
	// backward, so earlier view indices stay valid while editing
	for (auto it = ops.rbegin(); it != ops.rend(); ++it)
	{
		if (it->insert)
		{
			if (it->oldIndex >= doc->blockCount())
				cursor.movePosition(QTextCursor::End);
			else
				cursor.setPosition(
					doc->findBlockByNumber(it->oldIndex).position());
			cursor.insertText(QString(QChar('\n')).repeated(it->count));
		}
		else
		{
			const QTextBlock first = doc->findBlockByNumber(it->oldIndex);
			const QTextBlock last =
				doc->findBlockByNumber(it->oldIndex + it->count - 1);
			int from = first.position() - 1;
			int to = last.position() + last.length() - 1;
			if (from < 0)
			{
				// deleting from the top: take the separator after the
				// run instead of the one before it
				from = 0;
				to = qMin(to + 1, doc->characterCount() - 1);
			}
			cursor.setPosition(from);
			cursor.setPosition(to, QTextCursor::KeepAnchor);
			cursor.removeSelectedText();
		}
	}
	cursor.endEditBlock();
	m_recordingAlignment = false;
	if (m_undoOrder.size() > refsBefore)
		tagLastCommand(side, true, rawFlags, newGhosts);
	else
		// the edits merged into an existing command (defensive: Qt
		// does not merge across edit blocks today); keep that command
		// user-visible, it now carries the realignment too
		tagLastCommand(side, false, QList<bool>(), newGhosts);
	return true;
}

/** Reapply ghost markers to a whole pane. Undo/redo restores the text
    but not the block user data, so programmatic commands carry these
    snapshots. */
void FileCompareView::applyGhostFlags(int side, const QList<bool> &flags)
{
	int idx = 0;
	for (QTextBlock b = m_panes[side]->document()->begin(); b.isValid();
		b = b.next(), ++idx)
		b.setUserData(idx < flags.size() && flags.at(idx)
			? new GhostBlockData : nullptr);
}

/** Attach the flag snapshots (and the alignment marker) to the newest
    undo command recorded for a side. A joined edit block extends an
    existing command, so the entry may predate the current splice; only
    the first snapshot of the before-state is kept. */
void FileCompareView::tagLastCommand(int side, bool alignment,
	const QList<bool> &flagsBefore, const QList<bool> &flagsAfter)
{
	for (int k = m_undoOrder.size() - 1; k >= 0; --k)
	{
		if (m_undoOrder[k].side != side)
			continue;
		m_undoOrder[k].alignment = alignment;
		if (m_undoOrder[k].flagsBefore.isEmpty())
			m_undoOrder[k].flagsBefore = flagsBefore;
		m_undoOrder[k].flagsAfter = flagsAfter;
		return;
	}
}

/** Drop all undo state, documents and cross-pane order alike: the panes
    were rebuilt wholesale and nothing on the stacks matches them. */
void FileCompareView::resetUndoHistory()
{
	// nothing to undo, nothing auto-merged; LibreMerge: the files loaded
	// again too, where upstream's flag outlives a reload (OnFileReload)
	// and leaves Auto Merge disabled in that window for good
	m_autoMerged = false;
	m_syncing = true;
	for (int side = 0; side < m_paneCount; ++side)
	{
		QTextDocument *doc = m_panes[side]->document();
		doc->clearUndoRedoStacks();
		// re-anchor the clean state: clearing rewinds the revision but
		// leaves the old clean marker behind, and the next edit-block
		// close (e.g. the highlighter's deferred pass) would otherwise
		// flag the pristine document as modified. setModified(false)
		// alone is a no-op on an already-clean document, hence the
		// round trip.
		doc->setModified(true);
		doc->setModified(false);
		// (no change of the text tells of a cleared stack: the next change of
		// colors alone would pass for an edit)
		m_undoSteps[side] = doc->availableUndoSteps();
	}
	m_syncing = false;
	m_undoOrder.clear();
	m_redoOrder.clear();
}

/** Intra-line (word-level) diff spans, computed like upstream's
    CMergeDoc::GetWordDiffArray: the whole diff block is joined per side
    and diffed once, so the marks stay meaningful even when the sides have
    different line counts; a block of more than 21 lines is diffed line by
    line of the view instead (IsDiffPerLine), a ghost line as no text.
    None for a block that has lines on one side only, as
    CMergeEditView::GetAdditionalTextBlocks draws none there. */
void FileCompareView::computeWordSpans()
{
	m_wordSpans.clear();
	DIFFOPTIONS options = lm::currentDiffOptions();
	if (m_ignoreEol)
		options.bIgnoreEol = true;
	// the Compare/Merge page: a word ends at whitespace, or at the break
	// characters too (GetBreakType), and the colors go by character
	// unless by word (GetByteColoringOption)
	COptionsMgr *mgr = GetOptionsMgr();
	const int breakType = mgr != nullptr ? mgr->GetInt(OPT_BREAK_TYPE) : 1;
	const bool byteLevel = mgr == nullptr || !mgr->GetBool(OPT_BREAK_ON_WORDS);

	for (size_t b = 0; b < m_blocks.size(); ++b)
	{
		const Block &block = m_blocks[b];
		if (block.trivial || block.resolved)
			continue;
		int sidesWithLines = 0;
		int maxLen = 0;
		for (int side = 0; side < m_paneCount; ++side)
		{
			const int len = block.end[side] - block.begin[side] + 1;
			if (len > 0)
				++sidesWithLines;
			maxLen = qMax(maxLen, len);
		}
		if (sidesWithLines < 2)
			continue;
		constexpr int LineLimit = 20;
		if (block.viewEnd - block.viewBegin <= LineLimit)
		{
			computeWordSpans(static_cast<int>(b), block.begin, block.end, options,
				breakType, byteLevel);
			continue;
		}
		for (int k = 0; k < maxLen; ++k)
		{
			int first[3] = {};
			int last[3] = {};
			for (int side = 0; side < m_paneCount; ++side)
			{
				first[side] = block.begin[side] + k;
				last[side] = block.begin[side] + k <= block.end[side]
					? first[side] : first[side] - 1;
			}
			computeWordSpans(static_cast<int>(b), first, last, options, breakType,
				byteLevel);
		}
	}
}

/** The spans of the lines first..last of each side (none where last <
    first), diffed at once (GetWordDiffArrayInRange). */
void FileCompareView::computeWordSpans(int blockIndex, const int first[3], const int last[3],
	const DIFFOPTIONS &options, int breakType, bool byteLevel)
{
	QList<QByteArray> lineBytes[3];
	String joined[3];
	std::vector<int> lineStart[3];
	bool tooBig = false;
	for (int side = 0; side < m_paneCount; ++side)
	{
		String &text = joined[side];
		for (int line = first[side]; line <= last[side]; ++line)
		{
			if (line < 0 || line >= m_realLines[side].size())
				continue;
			lineStart[side].push_back(static_cast<int>(text.size()));
			const QByteArray utf8 = m_realLines[side].at(line).toUtf8();
			lineBytes[side].append(utf8);
			text.append(utf8.constData(), utf8.size());
			// with its line ending, as GetWordDiffArrayInRange joins
			// the lines: none after the file's last line without one
			if (line + 1 < m_realLines[side].size() || m_sides[side].hadFinalEol)
			{
				const QByteArray eol = m_realEols[side].value(line).toUtf8();
				text.append(eol.constData(), eol.size());
			}
		}
		if (text.size() > kMaxWordDiffBlockBytes)
			tooBig = true;
	}
	if (tooBig)
		return;

	// the line ends inside a block compare as the options say
	// (GetWordDiffArrayInRange)
	const strdiff::EolCompareMode eolMode = options.bIgnoreLineBreaks
		? strdiff::EOL_AS_SPACE
		: options.bIgnoreEol ? strdiff::EOL_IGNORE : strdiff::EOL_STRICT;
	const std::vector<strdiff::wdiff> wdiffs = strdiff::ComputeWordDiffs(
		m_paneCount, joined,
		!options.bIgnoreCase, eolMode,
		options.nIgnoreWhitespace, options.bIgnoreNumbers,
		breakType, byteLevel);

	for (const strdiff::wdiff &wd : wdiffs)
	{
		int sidesWithText = 0;
		for (int side = 0; side < m_paneCount; ++side)
			if (wd.end[side] >= wd.begin[side])
				++sidesWithText;
		const bool oneSided = (sidesWithText == 1);

		for (int side = 0; side < m_paneCount; ++side)
		{
			if (wd.end[side] < wd.begin[side])
			{
				// nothing on this side: keep a zero-length span at
				// the insertion point, so a thin marker shows where
				// the other side's text would land (WinMerge draws
				// its zero-width word diffs the same way, issue #6)
				const int pos = wd.begin[side];
				for (int li = 0;
					li < static_cast<int>(lineStart[side].size()); ++li)
				{
					const int start = lineStart[side][li];
					const int len = lineBytes[side].at(li).size();
					if (pos < start || pos > start + len)
						continue;
					WordSpan span;
					span.side = side;
					span.line = first[side] + li;
					span.blockIndex = blockIndex;
					span.oneSided = true;
					span.start = QString::fromUtf8(
						lineBytes[side].at(li).constData(),
						qBound(0, pos - start, len)).size();
					span.length = 0;
					m_wordSpans.push_back(span);
					break;
				}
				continue;
			}
			// split the byte range on the '\n' joins, one span per line
			for (int li = 0; li < static_cast<int>(lineStart[side].size()); ++li)
			{
				const int start = lineStart[side][li];
				const int len = lineBytes[side].at(li).size();
				const int b0 = qMax(wd.begin[side], start) - start;
				const int b1 = qMin(wd.end[side], start + len - 1) - start;
				if (b1 < b0 || b0 >= len)
					continue;
				WordSpan span;
				span.side = side;
				span.line = first[side] + li;
				span.blockIndex = blockIndex;
				span.oneSided = oneSided;
				byteRangeToU16(m_realLines[side].at(span.line), b0, b1,
					&span.start, &span.length);
				if (span.length > 0)
					m_wordSpans.push_back(span);
			}
		}
	}
}

bool FileCompareView::diffLineColors(size_t blockIndex, int side, int row,
	QColor *background, QColor *text) const
{
	const lm::DiffColors &C = lm::diffColors();
	const Block &block = m_blocks[blockIndex];
	const bool current = static_cast<int>(blockIndex) == m_current;
	const int len = qMax(0, block.end[side] - block.begin[side] + 1);
	const bool ghost = row >= len;
	*text = C.diffText;
	if (block.resolved)
	{
		// merged in place since the last recompare: its real lines look
		// like common text, its filler like an ignored difference's
		if (!ghost)
			return false;
		*background = C.trivialDeleted;
		*text = C.trivialText;
		return true;
	}
	// LF_SNP: of three files, the one that is as its neighbor (the first in
	// a difference of the third only, the third in one of the first only)
	if (m_paneCount == 3 && !block.trivial
		&& ((side == 0 && block.op == OP_3RDONLY) || (side == 2 && block.op == OP_1STONLY)))
	{
		*background = current ? (ghost ? C.selSnpDeleted : C.selSnp)
			: (ghost ? C.snpDeleted : C.snp);
		*text = current ? C.selSnpText : C.snpText;
		return true;
	}
	if (block.trivial)
	{
		// an ignored difference cannot be the current one
		*background = ghost ? C.trivialDeleted : C.trivial;
		*text = C.trivialText;
		return true;
	}
	// LF_MOVED: a line of a moved block; a filler line across from one
	// too (FlagMovedLines also asks where the block went, which the
	// moved lines here do not keep)
	bool moved = false;
	if (!ghost)
		moved = m_movedLines[side].contains(block.begin[side] + row);
	else if (m_paneCount == 2)
	{
		const int other = 1 - side;
		moved = row < block.end[other] - block.begin[other] + 1
			&& m_movedLines[other].contains(block.begin[other] + row);
	}
	if (!ghost)
	{
		if (current)
		{
			*background = moved ? C.selMoved : C.selDiff;
			*text = moved ? C.selMovedText : C.selDiffText;
		}
		else
		{
			*background = moved ? C.moved : C.diff;
			*text = moved ? C.movedText : C.diffText;
		}
		return true;
	}
	*background = current ? (moved ? C.selMovedDeleted : C.selDiffDeleted)
		: (moved ? C.movedDeleted : C.diffDeleted);
	return true;
}

void FileCompareView::applyHighlights()
{
	const lm::DiffColors &C = lm::diffColors();
	for (int side = 0; side < m_paneCount; ++side)
	{
		QList<QTextEdit::ExtraSelection> selections;
		QHash<int, QColor> gutterColors;
		QTextDocument *doc = m_panes[side]->document();

		// a difference's line: its background across the pane, and its
		// text in the difference's text color when the scheme has one (the
		// syntax colors give way to it, as upstream draws a line whose text
		// color is set)
		auto addLineSelection = [&](int viewLine, const QColor &color, const QColor &text) {
			const QTextBlock textBlock = doc->findBlockByNumber(viewLine);
			if (!textBlock.isValid())
				return;
			QTextEdit::ExtraSelection selection;
			selection.format.setBackground(color);
			selection.format.setProperty(QTextFormat::FullWidthSelection, true);
			selection.cursor = QTextCursor(textBlock);
			if (text.isValid() && textBlock.length() > 1)
			{
				selection.format.setForeground(text);
				selection.cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
			}
			selections.append(selection);
			gutterColors.insert(viewLine, color);
		};

		for (size_t b = 0; b < m_blocks.size(); ++b)
		{
			const Block &block = m_blocks[b];
			for (int v = block.viewBegin; v <= block.viewEnd; ++v)
			{
				QColor color;
				QColor text;
				if (diffLineColors(b, side, v - block.viewBegin, &color, &text))
					addLineSelection(v, color, text);
			}
		}

		// word-level spans on top of the line backgrounds; zero-length
		// spans become thin insertion markers, painted by the pane. None
		// with "View line differences" off (GetAdditionalTextBlocks)
		QList<DiffTextEdit::InsertionMarker> markers;
		const bool lineDiffs = lm::viewLineDifferences();
		m_drawnWordSpans[side] = 0;
		for (const WordSpan &span : m_wordSpans)
		{
			if (!lineDiffs || span.side != side
				|| span.line >= static_cast<int>(m_realToView[side].size()))
				continue;
			const QTextBlock textBlock = doc->findBlockByNumber(
				m_realToView[side][span.line]);
			if (!textBlock.isValid())
				continue;
			++m_drawnWordSpans[side];
			const bool current = (span.blockIndex == m_current);
			if (span.length == 0)
			{
				DiffTextEdit::InsertionMarker marker;
				marker.viewLine = m_realToView[side][span.line];
				marker.column = span.start;
				marker.color = current ? C.selWordDiffDeleted
				                       : C.wordDiffDeleted;
				markers.append(marker);
				continue;
			}
			QTextEdit::ExtraSelection selection;
			selection.format.setBackground(current
				? (span.oneSided ? C.selWordDiffDeleted : C.selWordDiff)
				: (span.oneSided ? C.wordDiffDeleted : C.wordDiff));
			// GetAdditionalTextBlocks: the word difference's text color
			// when the scheme has one
			const QColor wordText = current ? C.selWordDiffText : C.wordDiffText;
			if (wordText.isValid())
				selection.format.setForeground(wordText);
			QTextCursor cursor(textBlock);
			cursor.setPosition(textBlock.position() + span.start);
			cursor.setPosition(textBlock.position() + span.start + span.length,
				QTextCursor::KeepAnchor);
			selection.cursor = cursor;
			selections.append(selection);
		}
		m_panes[side]->setInsertionMarkers(markers);
		m_panes[side]->setHighlightSelections(selections);
		m_panes[side]->setGutterLineColors(gutterColors);
	}

	updateLocationBands();

	updateDiffPane();
}

/** The location pane's bands and ribbons, in the lines or rows the panes
    scroll by: worked out again with the highlights, and with Wrap Lines
    when the rows change. */
void FileCompareView::updateLocationBands()
{
	const lm::DiffColors &C = lm::diffColors();
	// location pane: upstream's blocks (CLocationView::CalculateBlocks and
	// OnDraw). It draws the significant differences only, cut where the
	// lines of a file give way to filler, each part in the colors its first
	// line has on every file; with moved blocks on, a moved part of the
	// first file is joined to where it went on the second. Upstream leaves
	// the last line of a difference at the very end out; not here.
	std::vector<LocationPane::Band> bands;
	std::vector<LocationPane::Ribbon> ribbons;
	COptionsMgr *mgr = GetOptionsMgr();
	const bool showMoved = mgr != nullptr && mgr->GetBool(OPT_CMP_MOVED_BLOCKS)
		&& m_paneCount == 2 && !m_diffStale;
	const int viewLines = m_panes[0]->document()->blockCount();
	// the lines that show, when the display filter hides some, or with
	// Wrap Lines their rows (CLocationView::CalculateBlocks goes by
	// GetSubLineIndex)
	const auto shownOf = [this](int viewLine) { return scrollRowOfView(viewLine); };
	for (size_t b = 0; b < m_blocks.size(); ++b)
	{
		const Block &block = m_blocks[b];
		if (block.trivial || block.viewEnd < block.viewBegin)
			continue;
		const bool current = (static_cast<int>(b) == m_current);
		const int rows = block.viewEnd - block.viewBegin + 1;
		int len[3] = {};
		int firstBlank = INT_MAX;
		int lastBlank = -1;
		for (int side = 0; side < m_paneCount; ++side)
		{
			len[side] = qMax(0, block.end[side] - block.begin[side] + 1);
			if (len[side] < rows)
			{
				firstBlank = qMin(firstBlank, block.viewBegin + len[side]);
				lastBlank = qMax(lastBlank, block.viewBegin + len[side]);
			}
		}
		std::vector<int> cuts{ block.viewBegin };
		for (const int cut : { firstBlank, lastBlank })
			if (cut > cuts.back() && cut <= block.viewEnd)
				cuts.push_back(cut);
		cuts.push_back(qMin(block.viewEnd + 1, viewLines));
		for (size_t c = 0; c + 1 < cuts.size(); ++c)
		{
			const int top = cuts[c];
			const int end = cuts[c + 1];
			if (end <= top)
				continue;
			for (int side = 0; side < m_paneCount; ++side)
			{
				// in the colors the part's first line has (GetLineColors2)
				QColor color;
				QColor text;
				if (!diffLineColors(b, side, top - block.viewBegin, &color, &text))
					continue; // merged: real lines look like common text
				const int first = shownOf(top);
				const int last = shownOf(end) - 1;
				if (last >= first)
					bands.push_back(LocationPane::Band{ side, first, last, color });
			}
			// (upstream's RightLineInMovedBlock, asked of the part's
			// first line on the first file)
			if (!showMoved || block.resolved || (top - block.viewBegin) >= len[0])
				continue;
			const auto there = m_movedRight.constFind(block.begin[0] + (top - block.viewBegin));
			if (there == m_movedRight.cend() || there.value() < 0
				|| there.value() >= static_cast<int>(m_realToView[1].size()))
				continue;
			const int otherView = m_realToView[1][there.value()];
			const int lines = shownOf(end) - shownOf(top);
			if (lines <= 0)
				continue;
			bool onCurrent = current;
			if (m_current >= 0 && m_current < static_cast<int>(m_blocks.size()))
				onCurrent = onCurrent || (m_blocks[m_current].viewBegin <= otherView
					&& otherView <= m_blocks[m_current].viewEnd);
			LocationPane::Ribbon ribbon{ 0, shownOf(top), shownOf(otherView), lines, onCurrent };
			// a part that goes on from the last one makes one ribbon with it
			if (!ribbons.empty())
			{
				LocationPane::Ribbon &previous = ribbons.back();
				if (previous.firstLine + previous.lines == ribbon.firstLine
					&& previous.otherFirstLine + previous.lines == ribbon.otherFirstLine)
				{
					previous.lines += ribbon.lines;
					previous.current = previous.current || ribbon.current;
					continue;
				}
			}
			ribbons.push_back(ribbon);
		}
	}
	m_locationPane->setBands(std::move(bands), qMax(1, scrollRowCount()));
	m_locationPane->setRibbons(std::move(ribbons), C.moved, C.selMoved);
	updateLocationViewport();
}

void FileCompareView::updateLocationViewport()
{
	int first = m_panes[0]->firstVisibleLine();
	if (!m_rowBefore.empty())
		first = m_panes[0]->verticalScrollBar()->value(); // the top row
	else if (!m_shownBefore.empty())
		first = m_shownBefore[qBound(0, first, static_cast<int>(m_shownBefore.size()) - 1)];
	m_locationPane->setViewport(first, m_panes[0]->visibleLineCount());
}

/** Fill the bottom diff pane with the current difference's content, one
    read-only row per file, using the selected-difference colors. */
void FileCompareView::updateDiffPane()
{
	if (!m_actDiffPane->isChecked())
		return;
	const lm::DiffColors &C = lm::diffColors();
	const bool valid = m_current >= 0
		&& m_current < static_cast<int>(m_blocks.size())
		&& !m_blocks[m_current].trivial && !m_blocks[m_current].resolved;
	for (int side = 0; side < m_paneCount; ++side)
	{
		QPlainTextEdit *edit = m_diffPaneEdits[side];
		if (!valid)
		{
			edit->setPlainText(QString());
			edit->setExtraSelections({});
			continue;
		}
		const Block &block = m_blocks[m_current];
		QStringList lines;
		constexpr int kMaxDiffPaneLines = 500;
		for (int line = block.begin[side];
			line <= block.end[side] && line < m_realLines[side].size(); ++line)
		{
			if (lines.size() >= kMaxDiffPaneLines)
			{
				lines.append(tr("\xE2\x80\xA6 (%1 more lines)")
					.arg(block.end[side] - line + 1));
				break;
			}
			lines.append(m_realLines[side].at(qMax(0, line)));
		}
		edit->setPlainText(lines.join(QChar('\n')));

		QList<QTextEdit::ExtraSelection> selections;
		QTextDocument *doc = edit->document();
		for (int i = 0; i < qMax(1, static_cast<int>(lines.size())); ++i)
		{
			const QTextBlock textBlock = doc->findBlockByNumber(i);
			if (!textBlock.isValid())
				continue;
			QTextEdit::ExtraSelection selection;
			selection.format.setBackground(C.selDiff);
			selection.format.setProperty(QTextFormat::FullWidthSelection, true);
			selection.cursor = QTextCursor(textBlock);
			if (C.selDiffText.isValid() && textBlock.length() > 1)
			{
				selection.format.setForeground(C.selDiffText);
				selection.cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
			}
			selections.append(selection);
		}
		for (const WordSpan &span : m_wordSpans)
		{
			if (!lm::viewLineDifferences() || span.side != side
				|| span.blockIndex != m_current)
				continue;
			const QTextBlock textBlock = doc->findBlockByNumber(
				span.line - block.begin[side]);
			if (!textBlock.isValid())
				continue;
			QTextEdit::ExtraSelection selection;
			selection.format.setBackground(
				span.oneSided ? C.selWordDiffDeleted : C.selWordDiff);
			if (C.selWordDiffText.isValid())
				selection.format.setForeground(C.selWordDiffText);
			QTextCursor cursor(textBlock);
			cursor.setPosition(textBlock.position() + span.start);
			cursor.setPosition(textBlock.position() + span.start + span.length,
				QTextCursor::KeepAnchor);
			selection.cursor = cursor;
			selections.append(selection);
		}
		edit->setExtraSelections(selections);
	}
}

void FileCompareView::updateStatus()
{
	QString text;
	if (m_diffStale)
		text = tr("Edited \xE2\x80\x94 press F5 to recompare");
	else
	{
		// MergeTextFormatter::GetDiffStatusString: the ignored differences
		// apart, out of the numbers
		int ignored = 0;
		for (const Block &block : m_blocks)
			if (block.trivial)
				++ignored;
		int index = 0;
		if (m_current >= 0)
		{
			for (int b = 0; b <= m_current && b < static_cast<int>(m_blocks.size()); ++b)
				if (!m_blocks[b].trivial && !m_blocks[b].resolved)
					++index;
		}
		if (ignored > 0)
			text = index > 0
				? tr("Diff. %1 of %2 (%3 ign.)").arg(index).arg(m_diffCount).arg(ignored)
				: m_diffCount == 1 ? tr("1 Difference (%1 ign.)").arg(ignored)
				: tr("%1 Differences (%2 ign.)").arg(m_diffCount).arg(ignored);
		else if (m_diffCount == 0)
			text = tr("Files are identical");
		else
			text = index > 0
				? tr("Difference %1 of %2").arg(index).arg(m_diffCount)
				: tr("%n difference(s) found", nullptr, m_diffCount);
		// the inline difference F4 selected in the current one
		if (index > 0 && m_curWordDiff.wordDiff >= 0 && m_curWordDiff.wordDiffCount > 0)
			text += tr(", Word Diff. %1 of %2").arg(m_curWordDiff.wordDiff + 1)
				.arg(m_curWordDiff.wordDiffCount);
	}
	bool modified = false;
	for (int side = 0; side < m_paneCount; ++side)
		modified = modified || m_sides[side].modified;
	if (modified)
		text += tr("  \xE2\x80\xA2 unsaved changes");
	m_status->setText(text);
	updateAutoMergeAction();
}

void FileCompareView::updatePaneStatus(int side)
{
	const QTextCursor cursor = m_panes[side]->textCursor();
	const int viewLine = cursor.blockNumber();
	int realLine = viewLine + 1;
	if (!m_lineNumbers[side].isEmpty() && viewLine < m_lineNumbers[side].size())
	{
		realLine = m_lineNumbers[side].at(viewLine);
		for (int v = viewLine; realLine < 0 && v >= 0; --v)
			realLine = m_lineNumbers[side].at(v);
		if (realLine < 0)
			realLine = 0;
	}
	const QString selection = selectionStatus(side);
	// a ghost line, OnUpdateCaret: the lines it is between, "Line: 12-13"
	if (isGhostBlock(cursor.block()))
	{
		m_posLabels[side]->setText(tr("Line: %1")
			.arg(QStringLiteral("%1-%2").arg(realLine).arg(realLine + 1)) + selection);
		return;
	}
	realLine = qMax(1, realLine);
	// like WinMerge, the column on screen (a tab taking it to the next tab
	// stop) and the character, each up to the line's end + 1
	const QTextBlock block = cursor.block();
	const int col = m_panes[side]->actualOffset(block, cursor.positionInBlock()) + 1;
	const int maxCol = m_panes[side]->actualOffset(block, block.length() - 1) + 1;
	const int ch = cursor.positionInBlock() + 1;
	const int maxCh = qMax(1, block.length());
	// and the line's ending where lines keep their own, none on a ghost
	// line (the "EOL:" part of OnUpdateCaret, its EolString's names)
	if (perLineEol(side) && !isGhostBlock(block))
	{
		QTextBlock last = m_panes[side]->document()->lastBlock();
		while (last.isValid() && isGhostBlock(last))
			last = last.previous();
		const QString eol = block == last && !m_sides[side].hadFinalEol
			? QString() : lineEol(side, block);
		const QString name = eol == QStringLiteral("\r\n") ? QStringLiteral("CRLF")
			: eol == QStringLiteral("\n") ? QStringLiteral("LF")
			: eol == QStringLiteral("\r") ? QStringLiteral("CR") : tr("None");
		m_posLabels[side]->setText(tr("Ln: %1  Col: %2/%3  Ch: %4/%5  EOL: %6")
			.arg(realLine).arg(col).arg(maxCol).arg(ch).arg(maxCh).arg(name) + selection);
		return;
	}
	m_posLabels[side]->setText(tr("Ln: %1  Col: %2/%3  Ch: %4/%5")
		.arg(realLine).arg(col).arg(maxCol).arg(ch).arg(maxCh) + selection);
}

/** CMergeStatusBar's "Sel:", with CGhostTextView's
    GetSelectedLineAndCharacterCount: the selected lines and characters,
    ghost and hidden lines left out, a line's ending counting as one. */
QString FileCompareView::selectionStatus(int side) const
{
	const QTextCursor cursor = m_panes[side]->textCursor();
	if (!cursor.hasSelection())
		return QString();
	const QTextDocument *doc = m_panes[side]->document();
	const auto [startX, startY] = viewPointOf(doc, cursor.selectionStart());
	const auto [endX, endY] = viewPointOf(doc, cursor.selectionEnd());
	QTextBlock lastReal = doc->lastBlock();
	while (lastReal.isValid() && isGhostBlock(lastReal))
		lastReal = lastReal.previous();
	int lines = 0;
	int chars = 0;
	int line = startY;
	for (QTextBlock block = doc->findBlockByNumber(startY); block.isValid() && line <= endY;
		block = block.next(), ++line)
	{
		if (isGhostBlock(block) || !block.isVisible())
			continue;
		int length = block.length() - 1;
		if (block != lastReal || m_sides[side].hadFinalEol)
			++length;
		chars += line == endY ? endX : length;
		if (line == startY)
			chars -= startX;
		if (line < endY || endX > 0)
			++lines;
	}
	if (lines == 0)
		return QString();
	return tr("  Sel: %1 | %2").arg(lines).arg(chars);
}

void FileCompareView::setSideCaption(int side, const QString &caption)
{
	if (side < 0 || side >= m_paneCount)
		return;
	m_sides[side].untitledCaption = false;
	m_sides[side].caption = caption;
	updateHeader(side);
}

void FileCompareView::updateHeader(int side)
{
	// upstream's UpdateHeaderPath: the description (or the display root's
	// path), or the path; given to the bar only when it changes
	const Side &s = m_sides[side];
	const QString text = (s.modified ? QStringLiteral("* ") : QString())
		+ (s.caption.isEmpty() ? s.path : s.caption);
	m_headers[side]->setPath(s.path);
	if (text == m_headerTexts[side])
		return;
	m_headerTexts[side] = text;
	m_headers[side]->setOriginalText(text);
}

/** RefreshOptions: plain text with "Highlight syntax" off, the type
    chosen in the menus kept, the others the extensions'. LibreMerge: by
    the rule the files open with (SetTextTypesByFileType), where upstream's
    takes each pane's own extension alone, and a file whose extension
    gives none lost the other's type it opened with. */
void FileCompareView::refreshSyntaxHighlighting()
{
	for (int i = 0; i < m_paneCount; ++i)
		if (m_highlighters[i] != nullptr)
			rebuildHighlighter(i);
}

LangServices::TextDefinition *FileCompareView::autoSyntaxDefinition(int pane, int contentPane) const
{
	// the extension's type; a file whose extension gives none takes that
	// of the last pane whose does
	if (LangServices::TextDefinition *own =
			SyntaxHighlighter::definitionForPath(highlightPath(m_sides[pane].path)))
		return own;
	LangServices::TextDefinition *typed = nullptr;
	for (int p = 0; p < m_paneCount; ++p)
		if (LangServices::TextDefinition *def =
				SyntaxHighlighter::definitionForPath(highlightPath(m_sides[p].path)))
			typed = def;
	if (typed != nullptr)
		return typed;
	// with none at all, CCrystalTextView::SetTextTypeByContent: XML by the
	// declaration on the first line
	static const QRegularExpression xmlDeclaration(QStringLiteral("^\\s*<\\?xml\\s+.+?\\?>\\s*$"));
	const QStringList lines = collectRealLines(qBound(0, contentPane, m_paneCount - 1));
	if (!lines.isEmpty() && xmlDeclaration.match(lines.first()).hasMatch())
		return LangServices::GetTextType(LangServices::SRC_XML);
	return nullptr;
}

void FileCompareView::rebuildHighlighter(int pane, int contentPane)
{
	LangServices::TextDefinition *def = m_syntaxManual[pane] != kAutoSyntax
		? LangServices::GetTextType(static_cast<LangServices::LanguageId>(m_syntaxManual[pane]))
		: autoSyntaxDefinition(pane, contentPane);
	m_highlighters[pane].reset();
	m_highlighters[pane] = std::make_unique<SyntaxHighlighter>(m_panes[pane]->document(), def);
	updateSyntaxLabel(pane);
}

int FileCompareView::syntaxType(int pane) const
{
	return pane >= 0 && pane < 3 && m_highlighters[pane] != nullptr
		? m_highlighters[pane]->languageType() : static_cast<int>(LangServices::SRC_PLAIN);
}

QString FileCompareView::syntaxLabelForTest(int pane) const
{
	return m_syntaxLabels[pane]->text();
}

void FileCompareView::updateSyntaxLabel(int pane)
{
	// plain text named so while the option colors the files
	const COptionsMgr *mgr = GetOptionsMgr();
	const int type = syntaxType(pane);
	m_syntaxLabels[pane]->setText(type == LangServices::SRC_PLAIN && mgr != nullptr
			&& mgr->GetBool(OPT_SYNTAX_HIGHLIGHT)
		? tr("Plain Text") : SyntaxHighlighter::typeName(type));
}

void FileCompareView::setSyntaxType(int type, int pane)
{
	// SetTextType, or SetTextTypeAuto, then FlushAndRescan
	for (int p = 0; p < m_paneCount; ++p)
	{
		if (pane >= 0 && p != pane)
			continue;
		m_syntaxManual[p] = type;
		rebuildHighlighter(p, pane < 0 ? 0 : pane);
	}
	rescan();
}

void FileCompareView::showSyntaxTypeMenu(int pane, const QPoint &globalPos)
{
	// "Auto Syntax" and every type, the current one selected, the list
	// enabled as View > Syntax Highlight's items are; the check box limits
	// the choice to this pane
	QList<int> types{ kAutoSyntax };
	QStringList names{ tr("Auto Syntax") };
	int selected = 1;
	for (int type = LangServices::SRC_PLAIN; type < LangServices::SRC_MAX_ENTRY; ++type)
	{
		if (type == syntaxType(pane))
			selected = static_cast<int>(types.size());
		types.append(type);
		names.append(SyntaxHighlighter::typeName(type));
	}
	const COptionsMgr *mgr = GetOptionsMgr();
	const lm::PopupList::Selection selection = lm::PopupList::show(this,
		m_syntaxLabels[pane]->font(), names, selected,
		mgr != nullptr && mgr->GetBool(OPT_SYNTAX_HIGHLIGHT), tr("Apply to this pane only"), false,
		globalPos);
	if (selection.index >= 0)
		setSyntaxType(types.at(selection.index), selection.checkBoxChecked ? pane : -1);
}

/** The panes in the color scheme's text colors (COLORINDEX_BKGND,
    NORMALTEXT, SELBKGND, SELTEXT, SELMARGIN for the margin, WHITESPACE
    for the location pane), and the theme's light or dark for the rest:
    status strips, headers, syntax colors and diff highlights again. */
void FileCompareView::applyTheme()
{
	const bool dark = lm::Theme::instance()->dark();
	const QColor background = lm::syntaxColor(COLORINDEX_BKGND);
	const QColor text = lm::syntaxColor(COLORINDEX_NORMALTEXT);
	QPalette pal;
	pal.setColor(QPalette::Base, background);
	pal.setColor(QPalette::Text, text);
	pal.setColor(QPalette::Window, lm::syntaxColor(COLORINDEX_SELMARGIN));
	pal.setColor(QPalette::Highlight, lm::syntaxColor(COLORINDEX_SELBKGND));
	pal.setColor(QPalette::HighlightedText, lm::syntaxColor(COLORINDEX_SELTEXT));
	// COLORINDEX_INTERMEDIATECOLOR: a third of the way from the
	// background to the text
	pal.setColor(QPalette::PlaceholderText, QColor(
		(text.red() + 2 * background.red()) / 3, (text.green() + 2 * background.green()) / 3,
		(text.blue() + 2 * background.blue()) / 3));
	const QString statusStyle = dark
		? QStringLiteral("QLabel { background: #2c2c2c; color: #b8b8b8; }")
		: QStringLiteral("QLabel { background: #ececec; color: #303030; }");
	for (int i = 0; i < 3; ++i)
	{
		m_panes[i]->setPalette(pal);
		// RefreshOptions: the panes' ghost lines, not the diff pane's
		m_panes[i]->setGhostLineStyle(lm::diffColors().deletedLineStyle);
		m_diffPaneEdits[i]->setPalette(pal);
		m_posLabels[i]->setStyleSheet(statusStyle);
		m_encLabels[i]->setStyleSheet(statusStyle);
		m_eolLabels[i]->setStyleSheet(statusStyle);
		m_syntaxLabels[i]->setStyleSheet(statusStyle);
		// syntax palettes are theme-specific: rebuild and rehighlight
		if (m_highlighters[i] != nullptr)
			rebuildHighlighter(i);
	}
	// CLocationView: the bars on COLORINDEX_WHITESPACE, their shadow the
	// system's button shadow
	QPalette locPal = m_locationPane->palette();
	locPal.setColor(QPalette::Base, lm::syntaxColor(COLORINDEX_WHITESPACE));
	locPal.setColor(QPalette::Mid, lm::systemColor(COLOR_BTNSHADOW));
	m_locationPane->setPalette(locPal);
	m_status->setStyleSheet(statusStyle);
	lm::applyToolbarTheme(this);
	updateHeaderStyles();
	applyHighlights();
}

void FileCompareView::updateHeaderStyles()
{
	updateAutoMergeAction();
	for (int i = 0; i < 3; ++i)
		m_headers[i]->setActive(i == m_activePane);
}

int FileCompareView::firstVisibleViewLine() const
{
	return m_panes[0]->firstVisibleLine();
}

int FileCompareView::cursorViewLineForTest(int side) const
{
	return m_panes[side]->textCursor().blockNumber();
}

void FileCompareView::setCursorViewLineForTest(int side, int viewLine)
{
	m_activePane = side;
	m_panes[side]->setTextCursor(QTextCursor(
		m_panes[side]->document()->findBlockByNumber(viewLine)));
}

void FileCompareView::selectForTest(int side, int fromLine, int fromChar, int toLine,
	int toChar)
{
	m_activePane = side;
	QTextDocument *doc = m_panes[side]->document();
	QTextCursor cursor(doc);
	cursor.setPosition(doc->findBlockByNumber(fromLine).position() + fromChar);
	cursor.setPosition(doc->findBlockByNumber(toLine).position() + toChar,
		QTextCursor::KeepAnchor);
	m_panes[side]->setTextCursor(cursor);
}

void FileCompareView::selectAllAndCopyForTest(int side)
{
	m_panes[side]->selectAll();
	m_panes[side]->copy();
}

QString FileCompareView::positionTextForTest(int side) const
{
	return m_posLabels[side]->text();
}

void FileCompareView::typeAtForTest(int side, int viewLine, const QString &text)
{
	const QTextBlock block =
		m_panes[side]->document()->findBlockByNumber(viewLine);
	if (!block.isValid())
		return;
	QTextCursor cursor(block);
	cursor.insertText(text);
}

QStringList FileCompareView::paths() const
{
	QStringList result;
	for (int side = 0; side < m_paneCount; ++side)
		result.append(m_sides[side].path);
	return result;
}

/** Upstream's ChangeFile: the files are opened again (OpenDocs), the
    new one in its pane with its description, the others as they are on
    disk with theirs, then MoveOnLoad. */
bool FileCompareView::changeFile(int side, const QString &path, const QString &description)
{
	if (side < 0 || side >= m_paneCount || path.isEmpty())
		return false;
	// PromptAndSaveIfNeeded
	if (m_savePrompt && !m_savePrompt())
		return false;
	QString error;
	if (!canLoad(path, &error))
	{
		lm::showError(this, error);
		return false;
	}
	Side &s = m_sides[side];
	const Side before = s;
	s.path = path;
	s.caption = description;
	s.described = !description.isEmpty();
	if (!reload(&error))
	{
		s.path = before.path;
		s.caption = before.caption;
		s.described = before.described;
		updateHeader(side);
		lm::showError(this, error);
		return false;
	}
	s.untitledCaption = false;
	// OpenDocs again: the types the extensions give, of that file and of
	// the panes that go by theirs
	m_syntaxManual[side] = kAutoSyntax;
	for (int p = 0; p < m_paneCount; ++p)
		if (m_syntaxManual[p] == kAutoSyntax)
			rebuildHighlighter(p);
	updateHeader(side);

	// MoveOnLoad: the first difference when the option asks, the first
	// line otherwise (after the reload's own move, one cycle later)
	QTimer::singleShot(0, this, [this]() {
		if (OptionsDialog::scrollToFirstDiff() && m_diffCount > 0)
		{
			gotoFirstDiff();
			if (OptionsDialog::scrollToFirstInlineDiff())
				scrollToFirstInlineDiff();
			return;
		}
		gotoLine(0, false, m_activePane, true);
	});

	// OpenDocs tells when the files are identical
	emit rescanned();
	emit pathsChanged();
	return true;
}

void FileCompareView::editActivePanePath()
{
	m_headers[m_activePane]->editPath();
}

/** The next difference to stop at: not an ignored one, not one merged
    since the comparison, and not one the display filter hides whole
    (upstream's Find...NonFilteredDiff). */
int FileCompareView::nextActive(int from, int direction) const
{
	for (int b = from + direction; b >= 0 && b < static_cast<int>(m_blocks.size()); b += direction)
		if (!m_blocks[b].trivial && !m_blocks[b].resolved && !blockFiltered(b))
			return b;
	return -1;
}

/** CMergeDoc::SetCurrentDiff: another current difference drops the inline
    one F4 selected, which the status bar tells. */
void FileCompareView::setCurrentDiff(int blockIndex)
{
	const int old = m_current;
	m_current = blockIndex;
	if (old != m_current)
	{
		m_curWordDiff = CurrentWordDiff();
		m_curWordDiff.diff = m_current;
	}
}

void FileCompareView::gotoDiff(int blockIndex, bool scroll)
{
	if (blockIndex < 0 || blockIndex >= static_cast<int>(m_blocks.size()))
		return;
	setCurrentDiff(blockIndex);
	// judged from where the panes are, applied after the cursor moves and
	// over its own scroll: a pane not sized yet (a comparison just opened)
	// would keep the scroll that brought the cursor into a line or two
	const int topLine = scroll ? diffScrollLine(blockIndex) : -1;
	for (int side = 0; side < m_paneCount; ++side)
	{
		const QTextBlock cursorBlock = m_panes[side]->document()
			->findBlockByNumber(qMax(0, m_blocks[blockIndex].viewBegin));
		QTextCursor cursor(cursorBlock);
		m_syncing = true;
		m_panes[side]->setTextCursor(cursor);
		if (topLine >= 0)
			m_panes[side]->verticalScrollBar()->setValue(topLine);
		m_syncing = false;
	}
	applyHighlights();
	updateStatus();
}

/** CMergeEditView::ShowDiff's scroll: none (-1) while the difference
    shows whole with CONTEXT_LINES_BELOW to spare under it
    (IsDiffVisible); otherwise the top line that puts its first line
    CONTEXT_LINES_ABOVE lines below the top, the most a step down can
    scroll, which tends to bring the next differences on screen too
    (issue #10). */
int FileCompareView::diffScrollLine(int blockIndex) const
{
	constexpr int contextLinesAbove = 5;
	constexpr int contextLinesBelow = 3;
	const Block &block = m_blocks[blockIndex];
	const DiffTextEdit *edit = m_panes[qBound(0, m_activePane, m_paneCount - 1)];
	const int top = edit->verticalScrollBar()->value();
	const int screenLines = edit->visibleLineCount();
	// in rows, with Wrap Lines (GetSubLineIndex): end is the last line's
	// first row
	const int start = scrollRowOfView(block.viewBegin);
	const int lastLine = qMax(block.viewBegin, block.viewEnd);
	const int end = scrollRowOfView(lastLine);
	// upstream's height, the last line's sublines plus one: a line more
	// than the difference has
	const int height = end - start + scrollRowsOfView(lastLine) + 1;
	if (start >= top && end < top + screenLines - contextLinesBelow
		&& height < screenLines)
		return -1;
	return start > contextLinesAbove ? start - contextLinesAbove : start;
}

/** Upstream's Next/PrevSignificantDiffFromLine, past the differences
    nextActive skips: the first to stop at that starts at the line or
    after it (direction +1), or ends at it or before it (-1). */
int FileCompareView::nextActiveFromLine(int viewLine, int direction) const
{
	const int count = static_cast<int>(m_blocks.size());
	for (int b = direction > 0 ? 0 : count - 1; b >= 0 && b < count; b += direction)
	{
		const Block &block = m_blocks[b];
		if (block.trivial || block.resolved || blockFiltered(b))
			continue;
		if (direction > 0 ? block.viewBegin >= viewLine : block.viewEnd <= viewLine)
			return b;
	}
	return -1;
}

/** Upstream's LineToDiff for a significant difference: the one the view
    line is in, -1 when it is in none. */
int FileCompareView::activeDiffAtLine(int viewLine) const
{
	for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
	{
		const Block &block = m_blocks[b];
		if (!block.trivial && !block.resolved
			&& viewLine >= block.viewBegin && viewLine <= block.viewEnd)
			return b;
	}
	return -1;
}

/** The line a search for the next or previous difference starts from:
    the active pane's cursor line, moved by the offset; the first line on
    screen when that is no line of the file (upstream's IsValidTextPosY
    and m_nTopLine). */
int FileCompareView::searchLine(int offset) const
{
	const DiffTextEdit *pane = m_panes[m_activePane];
	const int line = pane->textCursor().blockNumber() + offset;
	if (line < 0 || line >= pane->document()->blockCount())
		return pane->firstVisibleLine();
	return line;
}

/** Upstream's DeselectDiffIfCursorNotInCurrentDiff, on releasing the
    mouse button: a click outside the current difference leaves none
    current, so that the next and previous ones are those of the cursor. */
void FileCompareView::deselectDiffIfCursorNotInCurrentDiff(int side)
{
	if (m_current < 0 || m_current >= static_cast<int>(m_blocks.size()))
		return;
	const int line = m_panes[side]->textCursor().blockNumber();
	if (line >= m_blocks[m_current].viewBegin && line <= m_blocks[m_current].viewEnd)
		return;
	setCurrentDiff(-1);
	applyHighlights();
	updateStatus();
}

/** Upstream's OnNextdiff (FindNextNonFilteredDiff): the difference after
    the current one while that one is on screen; otherwise the next from
    the cursor, past the first line of the difference it may be in. */
void FileCompareView::gotoNextDiff()
{
	if (m_diffStale)
		recompare();
	int next = -1;
	if (m_current >= 0 && m_panes[m_activePane]->linesOnScreen(
			m_blocks[m_current].viewBegin, m_blocks[m_current].viewEnd))
		next = nextActive(m_current, +1);
	else
		next = nextActiveFromLine(searchLine(m_current >= 0 ? 1 : 0), +1);
	if (next >= 0)
		gotoDiff(next);
}

/** Upstream's OnPrevdiff, the same way back: past the last line of the
    difference the cursor may be in. */
void FileCompareView::gotoPrevDiff()
{
	if (m_diffStale)
		recompare();
	int prev = -1;
	if (m_current >= 0 && m_panes[m_activePane]->linesOnScreen(
			m_blocks[m_current].viewBegin, m_blocks[m_current].viewEnd))
		prev = nextActive(m_current, -1);
	else
		prev = nextActiveFromLine(searchLine(m_current >= 0 ? -1 : 0), -1);
	if (prev >= 0)
		gotoDiff(prev);
}

void FileCompareView::refreshByUser()
{
	// WinMerge's Rescan starts with CheckFileChanged; a Yes there has
	// reloaded the files by the time the comparison runs
	emit aboutToRescan();
	recompare();
	emit rescanned();
}

void FileCompareView::rescan()
{
	recompare();
	emit rescanned();
}

void FileCompareView::refreshLineDifferences()
{
	applyHighlights();
}

void FileCompareView::userEdited(bool immediate)
{
	if (!m_diffStale)
	{
		m_diffStale = true;
		updateStatus();
	}
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr || !mgr->GetBool(OPT_AUTOMATIC_RESCAN))
		return;
	// typing, pasting, deleting and the like wait for a second without
	// edits (IDT_RESCAN); a drag and drop rescans at once, here from a
	// clean stack, the drop being still under way
	if (immediate)
	{
		m_rescanTimer->stop();
		QTimer::singleShot(0, this, [this]() {
			if (m_diffStale)
				rescan();
		});
	}
	else
		m_rescanTimer->start();
}

bool FileCompareView::encodingsDiffer() const
{
	for (int side = 1; side < m_paneCount; ++side)
		if (m_sides[side].unicoding != m_sides[0].unicoding
			|| m_sides[side].codepage != m_sides[0].codepage
			|| m_sides[side].bom != m_sides[0].bom)
			return true;
	return false;
}

QString FileCompareView::changedPathOnDisk() const
{
	for (int side = 0; side < m_paneCount; ++side)
		if (lm::fileChangedOnDisk(m_sides[side].path, m_sides[side].stamp)
			== lm::FileChange::Changed)
			return m_sides[side].path;
	return QString();
}

bool FileCompareView::reload(QString *error)
{
	// refuse before touching anything: a pane already replaced could not
	// be put back (WinMerge closes the comparison at this point instead)
	for (int side = 0; side < m_paneCount; ++side)
		if (!m_sides[side].path.isEmpty() && !canLoad(m_sides[side].path, error))
			return false;

	const bool wasModified = isModified();
	// MoveOnLoad(nActivePane, pt.y): back to the cursor's line afterwards
	const int cursorLine = m_panes[m_activePane]->textCursor().blockNumber();
	bool loaded = true;
	for (int side = 0; side < m_paneCount && loaded; ++side)
	{
		Side &s = m_sides[side];
		if (!s.path.isEmpty())
		{
			loaded = loadSide(side, s.path, error);
			continue;
		}
		// an untitled pane starts over empty, like upstream's InitNew
		m_syncing = true;
		m_panes[side]->setPlainText(QString());
		m_panes[side]->document()->setModified(false);
		m_syncing = false;
		s.modified = false;
		updateHeader(side);
		updatePaneStatus(side);
	}

	// a file that went away between the check and the load leaves the
	// panes loaded so far: compare what is there either way
	suggestIgnoreEol();
	QString diffError;
	const bool compared = runDiff(&diffError);
	setCurrentDiff(-1);
	applyHighlights();
	updateStatus();
	updateHeaderStyles();
	// like opening, nothing of the reload is undoable
	resetUndoHistory();
	if (m_actSave != nullptr)
		m_actSave->setEnabled(isModified());
	if (wasModified != isModified())
		emit modifiedChanged(isModified());

	// deferred one cycle so the reloaded documents are laid out
	QTimer::singleShot(0, this, [this, cursorLine]() {
		for (int side = 0; side < m_paneCount; ++side)
		{
			QTextDocument *doc = m_panes[side]->document();
			const QTextBlock block = doc->findBlockByNumber(
				qBound(0, cursorLine, doc->blockCount() - 1));
			m_syncing = true;
			m_panes[side]->setTextCursor(QTextCursor(block));
			if (block.layout() != nullptr && block.layout()->lineCount() > 0)
				m_panes[side]->centerCursor();
			m_syncing = false;
		}
	});

	if (loaded && !compared && error != nullptr)
		*error = diffError;
	return loaded && compared;
}

void FileCompareView::recompare()
{
	QString error;
	if (!runDiff(&error))
		return;
	setCurrentDiff(-1);
	applyHighlights();
	updateStatus();
}

/** Merge one block from sourceSide into the target pane, updating the
    model in place (a full recompare would rebuild the documents and
    clear the undo history). The caller refreshes maps/highlights. */
void FileCompareView::applyBlockCopy(int blockIndex, int sourceSide,
	int targetSide, bool joinUndo)
{
	Block &block = m_blocks[blockIndex];
	const int target = targetSide;

	// the panes are ghost-aligned: the block occupies the same view range
	// everywhere, so the merge is an equal-length line replacement
	QTextDocument *srcDoc = m_panes[sourceSide]->document();
	QTextDocument *tgtDoc = m_panes[target]->document();
	QStringList newLines;
	QList<bool> ghost;
	for (int v = block.viewBegin; v <= block.viewEnd; ++v)
	{
		const QTextBlock b = srcDoc->findBlockByNumber(v);
		newLines.append(b.text());
		ghost.append(isGhostBlock(b));
	}

	const QTextBlock firstBlock = tgtDoc->findBlockByNumber(block.viewBegin);
	const QTextBlock lastBlock = tgtDoc->findBlockByNumber(block.viewEnd);
	if (!firstBlock.isValid() || !lastBlock.isValid())
		return;
	// snapshot of the target's ghost markers for undo/redo: Qt restores
	// the text but not the block user data. A joined step already has a
	// before-state on its command; reuse its after-state as the base.
	QList<bool> flagsBase;
	if (joinUndo)
	{
		for (int k = m_undoOrder.size() - 1; k >= 0; --k)
			if (m_undoOrder[k].side == target)
			{
				flagsBase = m_undoOrder[k].flagsAfter;
				break;
			}
	}
	if (flagsBase.isEmpty())
		for (QTextBlock b = tgtDoc->begin(); b.isValid(); b = b.next())
			flagsBase.append(b.userData() != nullptr);
	m_syncing = true;
	QTextCursor cursor(tgtDoc);
	// position before opening the edit block: undo restores the cursor
	// to the macro's starting position, which must be the merge spot,
	// not the top of the document
	cursor.setPosition(firstBlock.position());
	if (joinUndo)
		cursor.joinPreviousEditBlock();
	else
		cursor.beginEditBlock();
	cursor.setPosition(lastBlock.position() + lastBlock.length() - 1,
		QTextCursor::KeepAnchor);
	cursor.insertText(newLines.join(QChar('\n')));
	// the lines take their own endings along, as upstream's lines carry
	// theirs: kept where lines keep their own, a file that keeps one
	// ending giving them its own as it is saved
	QTextCursor line(tgtDoc);
	for (int v = block.viewBegin; v <= block.viewEnd; ++v)
	{
		const QTextBlock tb = tgtDoc->findBlockByNumber(v);
		const QString eol = lineEol(sourceSide, srcDoc->findBlockByNumber(v));
		QTextBlockFormat format = tb.blockFormat();
		setBlockEol(format, target, eol);
		line.setPosition(tb.position());
		line.setBlockFormat(format);
	}
	cursor.endEditBlock();
	for (int v = block.viewBegin; v <= block.viewEnd; ++v)
		tgtDoc->findBlockByNumber(v).setUserData(
			ghost.at(v - block.viewBegin) ? new GhostBlockData : nullptr);
	m_syncing = false;
	QList<bool> flagsAfter = flagsBase;
	for (int v = block.viewBegin; v <= block.viewEnd && v < flagsAfter.size(); ++v)
		flagsAfter[v] = ghost.at(v - block.viewBegin);
	tagLastCommand(target, false,
		joinUndo ? QList<bool>() : flagsBase, flagsAfter);
	for (int k = m_undoOrder.size() - 1; k >= 0; --k)
		if (m_undoOrder[k].side == target)
		{
			m_undoOrder[k].merge = true;
			break;
		}

	const int srcLen = qMax(0, block.end[sourceSide] - block.begin[sourceSide] + 1);
	const int tgtLen = qMax(0, block.end[target] - block.begin[target] + 1);
	const int delta = srcLen - tgtLen;
	block.end[target] = block.begin[target] + srcLen - 1;
	for (size_t b2 = blockIndex + 1; b2 < m_blocks.size(); ++b2)
	{
		m_blocks[b2].begin[target] += delta;
		m_blocks[b2].end[target] += delta;
	}
	block.resolved = true;
	m_curWordDiff = CurrentWordDiff();
	if (!block.trivial)
		--m_diffCount;
	m_wordSpans.erase(std::remove_if(m_wordSpans.begin(), m_wordSpans.end(),
		[blockIndex](const WordSpan &s) { return s.blockIndex == blockIndex; }),
		m_wordSpans.end());
	// spans of later blocks reference real line numbers, which shifted
	for (WordSpan &s : m_wordSpans)
		if (s.blockIndex > blockIndex && s.side == target)
			s.line += delta;
}

void FileCompareView::copyToRight(bool advance)
{
	// WinMerge's ID_L2R: relative to the active pane, so the middle pane
	// of a 3-way pushes into the right pane
	const int target = qMin(m_activePane + 1, m_paneCount - 1);
	copyCurrentDiff(target - 1, target, advance);
}

void FileCompareView::copyToLeft(bool advance)
{
	const int target = qMax(m_activePane - 1, 0);
	copyCurrentDiff(target + 1, target, advance);
}

void FileCompareView::copyFromLeft()
{
	// (MenuIDtoXY: none from the first pane)
	if (m_activePane > 0)
		copyCurrentDiff(m_activePane - 1, m_activePane, false);
}

void FileCompareView::copyFromRight()
{
	if (m_activePane < m_paneCount - 1)
		copyCurrentDiff(m_activePane + 1, m_activePane, false);
}

void FileCompareView::copyLines(int sourceSide, int targetSide)
{
	if (m_diffStale)
		recompare();
	if (sourceSide >= m_paneCount || targetSide >= m_paneCount
		|| sourceSide == targetSide)
		return;
	if (m_readOnly[targetSide])
	{
		m_status->setText(tr("The merge target is read-only."));
		return;
	}
	SelectionCopy(*this, sourceSide, targetSide).runLines();
}

void FileCompareView::copySelectedDiffToClipboard(int side)
{
	if (side < 0 || side >= m_paneCount)
		return;
	if (m_diffStale)
		recompare();
	const int diff = m_current >= 0 ? m_current
		: activeDiffAtLine(m_panes[m_activePane]->textCursor().blockNumber());
	if (diff < 0 || diff >= static_cast<int>(m_blocks.size()))
		return;
	const QString text = PaneLines(*this).diffText(side, diff);
	if (!text.isEmpty())
		QGuiApplication::clipboard()->setText(text);
}

/** The differences merged in place are gone, as upstream's rescan after
    every copy has them. */
void FileCompareView::rescanIfMerged()
{
	for (const Block &block : m_blocks)
		if (block.resolved)
		{
			recompare();
			return;
		}
}

void FileCompareView::selectLineDiff(bool reversed)
{
	if (m_diffStale)
		return;
	rescanIfMerged();
	LineDiffSelection selection(*this, m_activePane);
	const CurrentWordDiff found = selection.compute(reversed);
	if (found.diff == -1)
	{
		m_curWordDiff = found;
		updateStatus();
		lm::showInformation(this, tr("No differences found to select"));
		return;
	}
	// the difference F4 went into becomes the current one (SelectDiff,
	// scrolled to, no text selected), and the inline difference is
	// selected over the cursors that put at its first line
	if (found.diff != m_current)
		gotoDiff(found.diff);
	m_curWordDiff = found;
	selection.select();
	updateStatus();
}

/** LibreMerge: line filters are switched on, as the substitution filters
    are below; upstream adds the filter with them off, the default, and
    nothing changes on screen. */
void FileCompareView::addSelectionToLineFilters(int side)
{
	if (side < 0 || side >= m_paneCount || m_diffStale)
		return;
	const QTextCursor cursor = m_panes[side]->textCursor();
	if (!cursor.hasSelection())
		return;
	// (GetTextWithoutEmptys: no ghost line, nor a hidden one)
	QString text;
	const int start = cursor.selectionStart();
	const int end = cursor.selectionEnd();
	for (QTextBlock block = m_panes[side]->document()->findBlock(start);
		block.isValid() && block.position() <= end; block = block.next())
	{
		if (isGhostBlock(block) || !block.isVisible())
			continue;
		const int from = qMax(0, start - block.position());
		const int to = qMin(end - block.position(), block.length() - 1);
		text += block.text().mid(from, qMax(0, to - from));
		if (end >= block.position() + block.length())
			text += lineEol(side, block);
	}
	if (text.isEmpty())
		return;
	LineFiltersList filters;
	lm::copyLineFilters(&filters);
	filters.AddFilter(strutils::to_regex(text.toStdString()), true);
	lm::saveLineFilters(true, filters);
	rescan();
}

void FileCompareView::addLineDiffToSubstitutionFilters(int side)
{
	// (upstream: "Not clear what to do for a 3-way merge")
	if (side < 0 || m_paneCount != 2 || side >= m_paneCount || m_diffStale)
		return;
	rescanIfMerged();
	LineDiffSelection selection(*this, side);
	if (!selection.takeCurrent())
	{
		const CurrentWordDiff found = selection.compute(false);
		if (found.diff == -1)
		{
			lm::showInformation(this, tr("No differences found to add as substitution filter"));
			return;
		}
		// the status kept in step, the current difference left as it is
		if (found.diff == m_current)
		{
			m_curWordDiff = found;
			updateStatus();
		}
	}
	selection.select();
	const QString left = selection.selectedText(0);
	const QString right = selection.selectedText(1);
	if (left.isEmpty())
		return;
	const QString pair = QStringLiteral("\"%1\" <-> \"%2\"").arg(left, right);
	const String pattern = left.toStdString();
	const String replacement = right.toStdString();
	SubstitutionFiltersList filters;
	lm::copySubstitutionFilters(&filters);
	for (size_t f = 0; f < filters.GetCount(); ++f)
		if (filters.GetAt(f).pattern == pattern && filters.GetAt(f).replacement == replacement)
		{
			lm::showInformation(this, tr("The pair is already in the Substitution Filters list")
				+ QStringLiteral("\n\n") + pair);
			return;
		}
	if (!lm::askQuestion(this, tr("Add this change to Substitution Filters?")
			+ QStringLiteral("\n\n") + pair))
		return;
	filters.Add(pattern, replacement, false, true, false, true);
	filters.SetEnabled(true);
	lm::saveSubstitutionFilters(filters);
	rescan();
}

/** CMergeDoc::EqualCurrentWordDiff, for a pane's cursor. */
bool FileCompareView::equalCurrentWordDiff(int pane, const QTextCursor &cursor) const
{
	const QTextDocument *doc = cursor.document();
	const auto [startX, startY] = viewPointOf(doc, cursor.selectionStart());
	const auto [endX, endY] = viewPointOf(doc, cursor.selectionEnd());
	return m_curWordDiff.pane == pane && m_curWordDiff.startChar == startX
		&& m_curWordDiff.startLine == startY && m_curWordDiff.endChar == endX
		&& m_curWordDiff.endLine == endY;
}

/** Upstream's OnAllRight and OnAllLeft: "Copy all differences to other
    file?" first. */
void FileCompareView::copyAllToRight()
{
	if (!lm::askCopyAllDiffs(this))
		return;
	const int target = qMin(m_activePane + 1, m_paneCount - 1);
	copyAllFrom(target - 1, target);
}

void FileCompareView::copyAllToLeft()
{
	if (!lm::askCopyAllDiffs(this))
		return;
	const int target = qMax(m_activePane - 1, 0);
	copyAllFrom(target + 1, target);
}

void FileCompareView::copyCurrentDiff(int sourceSide, int targetSide, bool advance)
{
	if (m_diffStale)
		recompare();
	if (sourceSide >= m_paneCount || targetSide >= m_paneCount
		|| sourceSide == targetSide)
		return;
	// upstream's OnX2Y: text selected in the pane the copy goes from or
	// to, or the inline difference F4 selected, copies what the selection
	// takes in, as the copy granularity says; "and advance" goes on to the
	// next difference (OnX2YNext)
	if ((m_activePane == sourceSide || m_activePane == targetSide)
		&& (m_panes[m_activePane]->textCursor().hasSelection()
			|| equalCurrentWordDiff(sourceSide, m_panes[m_activePane]->textCursor())))
	{
		if (m_readOnly[targetSide])
		{
			m_status->setText(tr("The merge target is read-only."));
			return;
		}
		SelectionCopy(*this, sourceSide, targetSide).run();
		if (advance)
			gotoNextDiff();
		return;
	}
	// with no current difference, the one the cursor is in, and none when
	// it is in none
	if (m_current < 0)
		setCurrentDiff(activeDiffAtLine(m_panes[m_activePane]->textCursor().blockNumber()));
	if (m_current < 0 || m_current >= static_cast<int>(m_blocks.size()))
		return;
	if (m_blocks[m_current].trivial || m_blocks[m_current].resolved)
		return;
	const int target = targetSide;
	if (m_readOnly[target])
	{
		m_status->setText(tr("The merge target is read-only."));
		return;
	}

	const int mergedViewBegin = m_blocks[m_current].viewBegin;
	applyBlockCopy(m_current, sourceSide, target, false);
	refreshSideMaps(target);
	setSideModified(target, true);
	// the lines the copy wrote anew are hidden where they were
	applyHiddenLines();
	// ListCopy's FlushAndRescan tells when the files are now identical
	emit rescanned();

	if (advance)
	{
		// "copy and advance": land on the next remaining difference
		int next = nextActive(m_current, +1);
		if (next < 0)
			next = nextActive(m_current, -1);
		if (next >= 0)
		{
			gotoDiff(next);
			return;
		}
	}
	// like WinMerge's plain copy: stay on the merged spot
	setCurrentDiff(-1);
	for (int side = 0; side < m_paneCount; ++side)
	{
		QTextCursor cursor(m_panes[side]->document()->findBlockByNumber(
			qMax(0, mergedViewBegin)));
		m_syncing = true;
		m_panes[side]->setTextCursor(cursor);
		m_syncing = false;
	}
	applyHighlights();
	updateStatus();
}

void FileCompareView::copyAllFrom(int sourceSide, int targetSide)
{
	if (m_diffStale)
		recompare();
	if (sourceSide >= m_paneCount || targetSide >= m_paneCount
		|| sourceSide == targetSide)
		return;
	const int target = targetSide;
	if (m_readOnly[target])
	{
		m_status->setText(tr("The merge target is read-only."));
		return;
	}
	// CMergeDoc::CopyMultipleList: not with hidden lines among the
	// differences to copy
	if (hasInvisibleLines(0, static_cast<int>(m_blocks.size()) - 1))
	{
		showCannotCopyInvisibleLinesError(this);
		return;
	}

	bool first = true;
	for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
	{
		if (m_blocks[b].trivial || m_blocks[b].resolved)
			continue;
		// one undoable step for the whole merge
		applyBlockCopy(b, sourceSide, target, !first);
		first = false;
	}
	if (first)
		return; // nothing to copy
	refreshSideMaps(target);
	setSideModified(target, true);
	applyHiddenLines();
	setCurrentDiff(-1);
	applyHighlights();
	updateStatus();
	// CopyMultipleList's FlushAndRescan tells when the files are now
	// identical
	emit rescanned();
}

bool FileCompareView::canAutoMerge() const
{
	return m_paneCount == 3 && !isModified() && !m_autoMerged
		&& m_activePane >= 0 && m_activePane < 3 && !m_readOnly[m_activePane];
}

void FileCompareView::updateAutoMergeAction()
{
	if (m_actAutoMerge != nullptr)
		m_actAutoMerge->setEnabled(canAutoMerge());
}

void FileCompareView::autoMergeActive()
{
	if (canAutoMerge())
		autoMerge(m_activePane);
}

void FileCompareView::autoMerge(int dst)
{
	using lm::automerge::Result;
	if (m_paneCount < 3 || dst < 0 || dst > 2)
		return;
	if (m_diffStale)
		recompare();
	rescanIfMerged();
	const int base = 2 - dst;
	// LibreMerge: a read-only destination takes nothing, its encoding and
	// line endings included, as upstream's image path has it
	// (CopyDiff3Way); its text path copies into the buffer that refuses
	// the edits and reports merges that did not happen
	if (m_readOnly[dst])
	{
		int conflicts = 0;
		for (const Block &block : m_blocks)
			if (block.op == OP_DIFF && !block.trivial)
				++conflicts;
		lm::automerge::reportCompleted(this, base, 0, conflicts);
		return;
	}

	// the encoding and the line ending style (DoMergeValue), neither
	// marked modified nor undoable, as upstream's setEncoding and
	// SetCRLFMode
	const auto encoding = [this](int side) {
		return std::make_tuple(m_sides[side].unicoding, m_sides[side].codepage, m_sides[side].bom);
	};
	const auto [encodingResult, mergedEncoding] =
		lm::automerge::mergeValue(encoding(0), encoding(1), encoding(2), dst);
	if (encodingResult == Result::Merged)
	{
		std::tie(m_sides[dst].unicoding, m_sides[dst].codepage, m_sides[dst].bom) = mergedEncoding;
		updateEncodingLabels(dst);
	}
	lm::automerge::reportEncodingMerge(this, encodingResult);
	// (a file whose lines end in more than one way is a style of its own)
	const auto eolStyle = [this](int side) {
		return std::make_pair(m_sides[side].eol, m_sides[side].mixedEol);
	};
	const auto [eolResult, mergedEol] =
		lm::automerge::mergeValue(eolStyle(0), eolStyle(1), eolStyle(2), dst);
	if (eolResult == Result::Merged)
	{
		m_sides[dst].eol = mergedEol.first;
		m_sides[dst].mixedEol = mergedEol.second;
		updateEncodingLabels(dst);
	}
	lm::automerge::reportEolMerge(this, eolResult);

	// the destination's cursor, at its line's start, back on that line
	// afterwards
	const int cursorReal = realLineOfView(dst, m_panes[dst]->textCursor().blockNumber());
	// bottom up, one undoable step; with no hidden-lines refusal, as
	// ListCopy has none
	int merged = 0;
	int conflicts = 0;
	for (int b = static_cast<int>(m_blocks.size()) - 1; b >= 0; --b)
	{
		const Block &block = m_blocks[b];
		if (block.trivial || block.resolved)
			continue;
		const int source = lm::automerge::mergeableSource(block.op, dst);
		if (source >= 0)
		{
			applyBlockCopy(b, source, dst, merged > 0);
			++merged;
		}
		if (block.op == OP_DIFF)
			++conflicts;
	}
	if (merged > 0)
	{
		refreshSideMaps(dst);
		setSideModified(dst, true);
		applyHiddenLines();
		// FlushAndRescan
		recompare();
		if (cursorReal >= 0 && cursorReal < static_cast<int>(m_realToView[dst].size()))
		{
			m_syncing = true;
			m_panes[dst]->setTextCursor(QTextCursor(
				m_panes[dst]->document()->findBlockByNumber(m_realToView[dst][cursorReal])));
			m_syncing = false;
		}
		m_autoMerged = true;
		emit rescanned();
	}
	// FirstSignificant3wayDiff(THREEWAYDIFFTYPE_CONFLICT)
	for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
		if (m_blocks[b].op == OP_DIFF && !m_blocks[b].trivial)
		{
			gotoDiff(b);
			break;
		}
	updateAutoMergeAction();
	lm::automerge::reportCompleted(this, base, merged, conflicts);
}

void FileCompareView::gotoFirstDiff()
{
	if (m_diffStale)
		recompare();
	const int firstBlock = nextActive(-1, +1);
	if (firstBlock >= 0)
		gotoDiff(firstBlock);
}

void FileCompareView::scrollToFirstInlineDiff()
{
	// WinMerge's "scroll to first inline difference": place the cursor on
	// the first word-level difference of the current block, so long lines
	// scroll horizontally to where the change actually is. Like upstream
	// (worddiffs[0].begin[m_nThisPane]), the active pane's own span is
	// preferred, so the pane the user is looking at lands exactly on it.
	if (m_current < 0)
		return;
	const WordSpan *chosen = nullptr;
	for (const WordSpan &span : m_wordSpans)
	{
		if (span.blockIndex != m_current)
			continue;
		if (chosen == nullptr)
			chosen = &span;
		if (span.side == m_activePane)
		{
			chosen = &span;
			break;
		}
	}
	if (chosen == nullptr)
		return;
	if (qEnvironmentVariableIsSet("LM_DEBUG_EDITS"))
	{
		for (const WordSpan &s : m_wordSpans)
			if (s.blockIndex == m_current)
				fprintf(stderr, "[span] side=%d line=%d start=%d len=%d one=%d%s\n",
					s.side, s.line, s.start, s.length, s.oneSided,
					&s == chosen ? "  <-- escolhido" : "");
	}
	const WordSpan &span = *chosen;
	if (span.line < 0
		|| span.line >= static_cast<int>(m_realToView[span.side].size()))
		return;
	const int viewLine = m_realToView[span.side][span.line];
	DiffTextEdit *paneEdit = m_panes[span.side];
	const QTextBlock block =
		paneEdit->document()->findBlockByNumber(viewLine);
	if (!block.isValid())
		return;
	const int position = block.position()
		+ qMin(span.start, static_cast<int>(block.length()) - 1);
	QTextCursor cursor(block);
	cursor.setPosition(position);
	paneEdit->setTextCursor(cursor);

	// explicit horizontal scroll: WinMerge's EnsureVisible leaves the
	// inline difference ~5 characters from the left edge. The target x
	// comes from the block's real layout (cursorToX handles tab stops
	// and formats; raw font metrics overshot on lines with tabs, hiding
	// the change off-screen to the left), forcing the lazy layout first.
	// QPlainTextEdit's horizontal range only exists after the first
	// paint - when it is not there yet, the value is applied on the
	// scrollbar's own rangeChanged. No m_syncing guard: the sibling
	// panes follow, like WinMerge's UpdateSiblingScrollPos.
	paneEdit->document()->documentLayout()->blockBoundingRect(block);
	const QFontMetricsF metrics(paneEdit->font());
	int x = -1;
	if (block.layout() != nullptr)
	{
		const QTextLine line =
			block.layout()->lineForTextPosition(position - block.position());
		if (line.isValid())
			x = qRound(line.cursorToX(position - block.position()));
	}
	if (x < 0) // layout unavailable: metrics approximation
		x = qRound(metrics.horizontalAdvance(block.text().left(span.start)));
	const int margin = qRound(5 * metrics.horizontalAdvance(QLatin1Char(' ')));
	QScrollBar *hbar = paneEdit->horizontalScrollBar();
	auto apply = [paneEdit, hbar, x, margin]() {
		if (x > paneEdit->viewport()->width() - margin)
			hbar->setValue(qMax(0, x - margin));
	};
	if (hbar->maximum() > 0)
		apply();
	else
	{
		// the horizontal range appears after the first paint
		auto conn = std::make_shared<QMetaObject::Connection>();
		*conn = connect(hbar, &QAbstractSlider::rangeChanged,
			paneEdit, [apply, conn](int, int max) {
				if (max <= 0)
					return;
				QObject::disconnect(*conn);
				apply();
			});
	}
	// starting the app straight into a comparison relayouts the panes
	// when the window first shows, resetting the scroll: re-assert once
	// after the startup settles (idempotent)
	QTimer::singleShot(300, paneEdit, apply);
}

void FileCompareView::gotoLastDiff()
{
	if (m_diffStale)
		recompare();
	const int lastBlock = nextActive(static_cast<int>(m_blocks.size()), -1);
	if (lastBlock >= 0)
		gotoDiff(lastBlock);
}

void FileCompareView::swapSides()
{
	if (m_paneCount < 2)
		return;
	if (isModified() && lm::question(this, tr("LibreMerge"),
		tr("Swapping reloads both files. Discard unsaved changes?"))
			!= QMessageBox::Yes)
		return;

	QStringList newPaths = paths();
	const int last = newPaths.size() - 1;
	newPaths.swapItemsAt(0, last);
	std::swap(m_readOnly[0], m_readOnly[last]);
	QString captions[3];
	for (int i = 0; i < m_paneCount; ++i)
		captions[i] = m_sides[i].caption;
	std::swap(captions[0], captions[last]);

	QString error;
	if (!compare(newPaths, &error))
	{
		lm::warning(this, tr("LibreMerge"), error);
		return;
	}
	for (int i = 0; i < m_paneCount; ++i)
	{
		m_sides[i].caption = captions[i];
		updateHeader(i);
	}
	setSideModified(0, false);
	emit pathsChanged();
}

/** After an undo/redo that kept every pane's line count (merge splices
    always do), the alignment still holds: recompare in place to refresh
    the highlights without touching the undo stacks. Line-count changes
    fall back to the stale-marker flow (F5), which may rebuild. */
void FileCompareView::refreshAfterUndoRedo(const int countsBefore[3])
{
	// OnEditUndo and OnEditRedo's FlushAndRescan, which tells when the files
	// are now identical. With other lines than before, the alignment's edits
	// would clear the redo stack: the differences are only counted, and stay
	// out of date for the next comparison (the modified listener marked them)
	bool sameLines = true;
	for (int side = 0; side < m_paneCount; ++side)
		sameLines = sameLines
			&& m_panes[side]->document()->blockCount() == countsBefore[side];
	if (sameLines)
		recompare();
	else
		runDiff(nullptr, true);
	emit rescanned();
}

void FileCompareView::undoActive()
{
	int counts[3] = {};
	for (int side = 0; side < m_paneCount; ++side)
		counts[side] = m_panes[side]->document()->blockCount();
	const int topLine = m_panes[0]->verticalScrollBar()->value();
	bool undidReal = false;
	bool undidAny = false;
	UndoRef realRef;
	while (!m_undoOrder.isEmpty() && !undidReal)
	{
		const UndoRef ref = m_undoOrder.takeLast();
		if (ref.side >= m_paneCount
			|| !m_panes[ref.side]->document()->isUndoAvailable())
			continue; // stale entry (e.g. a rebuild cleared that stack)
		if (ref.alignment)
		{
			// a recompare's ghost edits: replay them silently and keep
			// going, the user asked to undo their own edit (WinMerge's
			// rescan ghosts live outside the undo history)
			m_syncing = true;
			m_panes[ref.side]->undo();
			if (!ref.flagsBefore.isEmpty())
				applyGhostFlags(ref.side, ref.flagsBefore);
			if (!m_sides[ref.side].modified)
				m_panes[ref.side]->document()->setModified(false);
			m_syncing = false;
		}
		else
		{
			m_panes[ref.side]->undo();
			if (!ref.flagsBefore.isEmpty())
				applyGhostFlags(ref.side, ref.flagsBefore);
			undidReal = true;
			realRef = ref;
		}
		refreshSideMaps(ref.side);
		m_redoOrder.append(ref);
		undidAny = true;
	}
	if (undidAny)
	{
		refreshAfterUndoRedo(counts);
		// like WinMerge's OnEditUndo: the viewport stays where it was,
		// and the difference at the undone spot is selected again so it
		// can simply be merged once more
		m_syncing = true;
		for (int i = 0; i < m_paneCount; ++i)
			m_panes[i]->verticalScrollBar()->setValue(topLine);
		m_syncing = false;
		if (undidReal && realRef.merge)
			selectDiffAtViewLine(realRef.viewLine);
		else if (!undidReal)
		{
			m_diffStale = true;
			updateStatus();
		}
		autoMergedUndone();
		return;
	}
	m_panes[m_activePane]->undo();
	autoMergedUndone();
}

/** OnEditUndo's end: with nothing left to undo, Auto Merge again. */
void FileCompareView::autoMergedUndone()
{
	for (const UndoRef &ref : m_undoOrder)
		if (!ref.alignment && ref.side < m_paneCount
			&& m_panes[ref.side]->document()->isUndoAvailable())
			return;
	m_autoMerged = false;
	updateAutoMergeAction();
}

void FileCompareView::redoActive()
{
	int counts[3] = {};
	for (int side = 0; side < m_paneCount; ++side)
		counts[side] = m_panes[side]->document()->blockCount();
	const int topLine = m_panes[0]->verticalScrollBar()->value();
	bool redidReal = false;
	bool redidAny = false;
	while (!m_redoOrder.isEmpty())
	{
		const UndoRef ref = m_redoOrder.last();
		if (ref.side >= m_paneCount
			|| !m_panes[ref.side]->document()->isRedoAvailable())
		{
			m_redoOrder.removeLast();
			continue;
		}
		// one user edit per redo; the alignment edits that followed it
		// (a recompare between the edit and now) replay silently after
		if (redidReal && !ref.alignment)
			break;
		m_redoOrder.removeLast();
		if (ref.alignment)
		{
			m_syncing = true;
			m_panes[ref.side]->redo();
			if (!ref.flagsAfter.isEmpty())
				applyGhostFlags(ref.side, ref.flagsAfter);
			if (!m_sides[ref.side].modified)
				m_panes[ref.side]->document()->setModified(false);
			m_syncing = false;
		}
		else
		{
			m_panes[ref.side]->redo();
			if (!ref.flagsAfter.isEmpty())
				applyGhostFlags(ref.side, ref.flagsAfter);
			redidReal = true;
		}
		refreshSideMaps(ref.side);
		m_undoOrder.append(ref);
		redidAny = true;
	}
	if (redidAny)
	{
		refreshAfterUndoRedo(counts);
		m_syncing = true;
		for (int i = 0; i < m_paneCount; ++i)
			m_panes[i]->verticalScrollBar()->setValue(topLine);
		m_syncing = false;
		return;
	}
	m_panes[m_activePane]->redo();
}

void FileCompareView::selectDiffAtCursor()
{
	if (m_diffStale)
		recompare();
	selectDiffAtViewLine(m_panes[m_activePane]->textCursor().blockNumber());
}

void FileCompareView::focusNextPane()
{
	m_activePane = (m_activePane + 1) % m_paneCount;
	m_panes[m_activePane]->setFocus();
	updateHeaderStyles();
}

/** Select (without scrolling) the difference covering the given view
    line, mirroring upstream's OnCurdiff after a merge undo. */
void FileCompareView::selectDiffAtViewLine(int viewLine)
{
	const int b = activeDiffAtLine(viewLine);
	if (b >= 0)
		gotoDiff(b, false);
}

void FileCompareView::showFind()
{
	m_search[m_activePane]->editFind();
}

void FileCompareView::showReplace()
{
	m_search[m_activePane]->editReplace();
}

void FileCompareView::showMarker()
{
	m_search[m_activePane]->editMark();
}

void FileCompareView::findRepeat(bool control, bool shift)
{
	m_search[m_activePane]->editRepeat(control, shift);
}

bool FileCompareView::activePaneEditable() const
{
	return !m_readOnly[m_activePane];
}

void FileCompareView::setReadOnlySides(const QList<bool> &readOnly)
{
	for (int i = 0; i < 3 && i < readOnly.size(); ++i)
		m_readOnly[i] = readOnly.at(i);
}

bool FileCompareView::isModified() const
{
	for (int side = 0; side < m_paneCount; ++side)
		if (m_sides[side].modified)
			return true;
	return false;
}

void FileCompareView::setSideModified(int side, bool modified)
{
	const bool was = isModified();
	m_sides[side].modified = modified;
	if (m_actSave != nullptr)
		m_actSave->setEnabled(isModified());
	updateHeader(side);
	updateStatus();
	if (was != isModified())
		emit modifiedChanged(isModified());
}

bool FileCompareView::saveModified(QString *error)
{
	bool savedAny = false;
	for (int side = 0; side < m_paneCount; ++side)
	{
		if (!m_sides[side].modified)
			continue;
		const SaveResult result = saveSide(side, error);
		if (result == SaveResult::Failed)
			return false;
		savedAny = savedAny || result == SaveResult::Saved;
	}
	if (savedAny)
	{
		// a folder comparison that opened this tab updates its row from
		// this, like WinMerge's UpdateChangedItem; refresh the count
		// first so it reflects what was written
		if (m_diffStale)
			recompare();
		emit fileSaved(paths(), m_diffCount);
	}
	return true;
}

QList<int> FileCompareView::modifiedSideIndexes() const
{
	QList<int> sides;
	for (int side = 0; side < m_paneCount; ++side)
		if (m_sides[side].modified)
			sides.append(side);
	return sides;
}

QString FileCompareView::sideLabel(int side) const
{
	const Side &s = m_sides[side];
	if (!s.path.isEmpty())
		return s.path;
	return s.caption.isEmpty() ? tr("Untitled") : s.caption;
}

bool FileCompareView::saveSideAt(int side, QString *error)
{
	if (side < 0 || side >= m_paneCount)
		return false;
	const SaveResult result = saveSide(side, error);
	if (result == SaveResult::Failed)
		return false;
	// declining to overwrite is no failure: the caller goes on, as after
	// WinMerge's DoSave
	if (result == SaveResult::Declined)
		return true;
	if (m_diffStale)
		recompare();
	emit fileSaved(paths(), m_diffCount);
	return true;
}

FileCompareView::SaveResult FileCompareView::saveSide(int side, QString *error)
{
	Side &s = m_sides[side];

	// WinMerge's DoSave: writing over a file another application changed
	// since it was loaded here asks first; No leaves the file and the
	// pane's unsaved changes as they are
	if (lm::fileChangedOnDisk(s.path, s.stamp) == lm::FileChange::Changed
		&& !lm::askOverwriteChangedFile(this, s.path))
		return SaveResult::Declined;

	// untitled panes (File > New) ask for a name on first save
	if (s.path.isEmpty())
	{
		const QString chosen = lm::askSaveAsPath(this, tr("Save As"));
		if (chosen.isEmpty())
		{
			if (error != nullptr)
				*error = tr("save canceled");
			return SaveResult::Failed;
		}
		s.path = chosen;
		s.untitledCaption = false;
		s.caption.clear();
		s.described = false;
		m_highlighters[side] = std::make_unique<SyntaxHighlighter>(
			m_panes[side]->document(), highlightPath(chosen));
		updateHeader(side);
		emit pathsChanged();
	}

	// the command line's output path takes what is saved, and the pane
	// goes on with it once written (DoSave's m_strSaveAsPath)
	const QString target = m_saveAsPath.isEmpty() ? s.path : m_saveAsPath;
	const QDateTime originalTime = lm::timeToPreserve(target);

	// DoSave's CreateBackup, as Options > Backup Files says: a backup
	// that fails and is not gone past leaves the file as it is
	if (!lm::createBackup(this, false, target))
	{
		if (error != nullptr)
			*error = tr("save canceled");
		return SaveResult::Failed;
	}

	UniStdioFile file;
	if (!file.OpenCreate(target.toStdString()))
	{
		if (error != nullptr)
			*error = tr("cannot write %1").arg(target);
		return SaveResult::Failed;
	}
	file.SetUnicoding(static_cast<ucr::UNICODESET>(s.unicoding));
	file.SetCodepage(s.codepage);
	file.SetBom(s.bom);
	file.WriteBom();

	// ghost alignment lines are visual only: never write them. Each line
	// ends as the file does, or as its own in a file of mixed endings
	QStringList eols;
	const QStringList lines = collectRealLines(side, nullptr, &eols);
	for (int i = 0; i < lines.size(); ++i)
	{
		file.WriteString(lines.at(i).toStdString());
		if (i + 1 < lines.size() || s.hadFinalEol)
			file.WriteString(eols.at(i).toStdString());
	}
	file.Close();
	lm::restoreFileTime(target, originalTime);
	if (target != s.path)
	{
		s.path = target;
		updateHeader(side);
		emit pathsChanged();
	}
	// what is on disk now is this pane's content: no change to report
	s.stamp = lm::fileStamp(s.path);
	m_syncing = true;
	m_panes[side]->document()->setModified(false);
	m_syncing = false;
	setSideModified(side, false);
	return SaveResult::Saved;
}

// --- WinMerge's display filter of the file window ---

/** CMergeDoc::HideLines, its display filter part (the diff context, the
    other thing upstream hides lines by, is not here): a line the filter's
    expression does not hold for is hidden in every pane. Nothing is
    hidden without a filter, or by one that does not parse. */
void FileCompareView::hideLines()
{
	QList<bool> hidden;
	if (lm::lineFilterHides(m_displayFilter.get()))
	{
		QList<lm::ComparedFile> files;
		for (int side = 0; side < m_paneCount; ++side)
			files.append({ m_sides[side].path, m_sides[side].unicoding, m_sides[side].codepage,
				m_sides[side].bom });
		hidden = lm::linesHiddenByFilter(m_displayFilter.get(), LineProvider(this), files,
			m_diffCount, ignoredDiffCount());
	}
	m_hiddenLines = hidden;
	applyHiddenLines();
}

/** Hand the hidden lines to the panes, again after something wrote lines
    anew (a merge): a new line shows until told otherwise. */
void FileCompareView::applyHiddenLines()
{
	const bool any = m_hiddenLines.contains(true);
	m_shownBefore.clear();
	if (any)
	{
		m_shownBefore.resize(m_hiddenLines.size() + 1);
		int shown = 0;
		for (int line = 0; line < m_hiddenLines.size(); ++line)
		{
			m_shownBefore[line] = shown;
			shown += m_hiddenLines.at(line) ? 0 : 1;
		}
		m_shownBefore[m_hiddenLines.size()] = shown;
	}
	m_syncing = true;
	for (int side = 0; side < m_paneCount; ++side)
	{
		// only while the pane has the lines the filter looked at
		if (any && m_panes[side]->document()->blockCount() != m_hiddenLines.size())
			continue;
		m_panes[side]->setHiddenLines(any ? m_hiddenLines : QList<bool>());
	}
	// the panes scroll by the lines that show: level them again
	const int active = qBound(0, m_activePane, m_paneCount - 1);
	const int value = m_panes[active]->verticalScrollBar()->value();
	for (int side = 0; side < m_paneCount; ++side)
		if (side != active)
			m_panes[side]->verticalScrollBar()->setValue(value);
	m_syncing = false;
}

/** CMergeEditView::IsDiffFiltered: every line of the difference is
    hidden. */
bool FileCompareView::blockFiltered(int blockIndex) const
{
	if (m_shownBefore.empty())
		return false;
	const Block &block = m_blocks[blockIndex];
	const int lines = static_cast<int>(m_shownBefore.size()) - 1;
	const int first = qBound(0, block.viewBegin, lines);
	const int last = qBound(0, block.viewEnd + 1, lines);
	return m_shownBefore[last] == m_shownBefore[first];
}

/** CMergeDoc::HasInvisibleLines over the differences there are to copy,
    firstDiff to lastDiff: one of them has a hidden line. */
bool FileCompareView::hasInvisibleLines(int firstDiff, int lastDiff) const
{
	if (m_shownBefore.empty())
		return false;
	const int lines = static_cast<int>(m_shownBefore.size()) - 1;
	for (int b = qMax(0, firstDiff);
		b <= lastDiff && b < static_cast<int>(m_blocks.size()); ++b)
	{
		const Block &block = m_blocks[b];
		if (block.trivial || block.resolved)
			continue;
		const int first = qBound(0, block.viewBegin, lines);
		const int last = qBound(0, block.viewEnd + 1, lines);
		if (m_shownBefore[last] - m_shownBefore[first] < last - first)
			return true;
	}
	return false;
}

QString FileCompareView::displayFilter() const
{
	return QString::fromStdString(m_displayFilter->GetStringOrExpression());
}

void FileCompareView::ensureFilterBar()
{
	if (m_filterBar != nullptr)
		return;
	m_filterBar = new DisplayFilterBar(DisplayFilterBar::Lines, this);
	// under the toolbar, above the panes
	m_layout->insertWidget(1, m_filterBar);
	connect(m_filterBar, &DisplayFilterBar::applyRequested, this,
		&FileCompareView::applyDisplayFilter);
	connect(m_filterBar, &DisplayFilterBar::closeRequested, this,
		&FileCompareView::closeDisplayFilterBar);
}

/** CMergeEditFrame::HideFilterBar: the bar goes away; the filter it
    applied stays in use. */
void FileCompareView::hideFilterBar()
{
	if (m_filterBar == nullptr)
		return;
	m_filterBar->hide();
	m_filterBar->deleteLater(); // it may be the one asking
	m_filterBar = nullptr;
}

/** CMergeEditFrame::OnDisplayFilterBarClose. */
void FileCompareView::closeDisplayFilterBar()
{
	hideFilterBar();
	m_panes[qBound(0, m_activePane, m_paneCount - 1)]->setFocus();
}

void FileCompareView::showDisplayFilterBar()
{
	ensureFilterBar();
	if (!displayFilter().isEmpty())
		m_filterBar->setFilterText(displayFilter());
	m_filterBar->focusField();
}

void FileCompareView::toggleDisplayFilterBar()
{
	if (m_filterBar == nullptr)
		ensureFilterBar();
	else
		hideFilterBar();
}

void FileCompareView::applyDisplayFilter()
{
	if (m_filterBar == nullptr)
		return;
	QGuiApplication::setOverrideCursor(Qt::WaitCursor);
	// the text as it is typed: saving it reads the list again, which puts
	// its latest entry in the field
	const QString text = m_filterBar->filterText();
	m_filterBar->saveFilterText();
	m_displayFilter->SetStringOrExpression(text.toStdString());
	if (!text.isEmpty()
		&& m_displayFilter->GetFilterExpression().errorCode == FILTER_ERROR_NO_ERROR)
		m_filterBar->setFilterApplied(true);
	// FlushAndRescan(true): the comparison runs again, and hides the lines
	recompare();
	m_panes[qBound(0, m_activePane, m_paneCount - 1)]->setFocus();
	QGuiApplication::restoreOverrideCursor();
}

void FileCompareView::setDisplayLineFilter(const QString &filter)
{
	m_displayFilter->SetStringOrExpression(filter.toStdString());
}

void FileCompareView::syncDisplayLineFilterUI()
{
	ensureFilterBar();
	const QString filter = displayFilter();
	m_filterBar->setFilterText(filter);
	// CBN_EDITCHANGE: the field checked and no longer applied
	m_filterBar->setFilterApplied(false);
	if (!filter.isEmpty()
		&& m_displayFilter->GetFilterExpression().errorCode == FILTER_ERROR_NO_ERROR)
		m_filterBar->setFilterApplied(true);
}

void FileCompareView::addToDisplayFilter(const QString &text)
{
	m_displayFilter->AddToExpression(
		_T("Line contains ") + LineFilterHelper::Quote(text.toStdString()), _T("AND"));
	ensureFilterBar();
	m_filterBar->setFilterText(displayFilter());
	applyDisplayFilter();
}

void FileCompareView::addSelectionToDisplayFilter(int side)
{
	if (side < 0 || side >= m_paneCount)
		return;
	const QTextCursor cursor = m_panes[side]->textCursor();
	const QTextDocument *doc = m_panes[side]->document();
	QString text;
	if (cursor.hasSelection()
		&& doc->findBlock(cursor.selectionStart()) == doc->findBlock(cursor.selectionEnd()))
		text = cursor.selectedText();
	if (text.isEmpty())
	{
		QTextCursor word = cursor;
		word.setPosition(cursor.position());
		word.select(QTextCursor::WordUnderCursor);
		text = word.selectedText();
	}
	if (!text.isEmpty())
		addToDisplayFilter(text);
}

/** WinMerge's pane menu (IDR_POPUP_MERGEVIEW, CMergeEditView::OnContextMenu),
    above Qt's own items and Go to below them. Its Scripts need plugins, and
    its Go to Definition, Go to Moved Line, Open and Shell Menu are not
    here. */
void FileCompareView::buildPaneMenu(int side, QMenu *menu)
{
	m_activePane = side;
	updateHeaderStyles();
	QAction *first = menu->actions().value(0);
	const auto addItem = [menu](QAction *before, const QString &text, const QString &name,
		bool enabled, const QKeySequence &shortcut) {
		auto *action = new QAction(text, menu);
		action->setObjectName(name);
		action->setEnabled(enabled);
		if (!shortcut.isEmpty())
		{
			action->setShortcut(shortcut);
			action->setShortcutVisibleInContextMenu(true);
		}
		menu->insertAction(before, action);
		return action;
	};

	// the copies from and to this pane, by the other panes' names; the keys
	// are those of its neighbors, and a pane of three's far side has none
	struct CopyItem
	{
		QString text;
		QString lines;
		int source;
		int target;
		QKeySequence shortcut;
	};
	const int last = m_paneCount - 1;
	const bool threeWay = m_paneCount == 3;
	const QKeySequence altLeft(Qt::ALT | Qt::Key_Left);
	const QKeySequence altRight(Qt::ALT | Qt::Key_Right);
	const QKeySequence altShiftLeft(Qt::ALT | Qt::SHIFT | Qt::Key_Left);
	const QKeySequence altShiftRight(Qt::ALT | Qt::SHIFT | Qt::Key_Right);
	const auto toMiddle = [&](int source) {
		return CopyItem{ tr("Copy to Middle"), tr("Copy Selected Lines to Middle"), source, 1, {} };
	};
	const auto fromMiddle = [&](int target) {
		return CopyItem{ tr("Copy from Middle"), tr("Copy Selected Lines from Middle"), 1, target, {} };
	};
	const auto toRight = [&](int source, const QKeySequence &key) {
		return CopyItem{ tr("C&opy to Right"), tr("Copy Selected Lines to Right"), source, last, key };
	};
	const auto fromRight = [&](int target, const QKeySequence &key) {
		return CopyItem{ tr("Copy fro&m Right"), tr("Copy Selected Lines from Right"), last, target, key };
	};
	const auto toLeft = [&](int source, const QKeySequence &key) {
		return CopyItem{ tr("Cop&y to Left"), tr("Copy Selected Lines to Left"), source, 0, key };
	};
	const auto fromLeft = [&](int target, const QKeySequence &key) {
		return CopyItem{ tr("Copy &from Left"), tr("Copy Selected Lines from Left"), 0, target, key };
	};
	QList<CopyItem> copies;
	if (!threeWay)
		copies = side == 0 ? QList<CopyItem>{ toRight(0, altRight), fromRight(0, altShiftLeft) }
			: QList<CopyItem>{ toLeft(last, altLeft), fromLeft(last, altShiftRight) };
	else if (side == 0)
		copies = { toMiddle(0), toRight(0, {}), fromMiddle(0), fromRight(0, {}) };
	else if (side == 1)
		copies = { toLeft(1, altLeft), toRight(1, altRight), fromLeft(1, altShiftRight),
			fromRight(1, altShiftLeft) };
	else
		copies = { toMiddle(last), toLeft(last, {}), fromMiddle(last), fromLeft(last, {}) };

	// OnUpdateX2Y; while out of date the copy itself compares again first
	const bool copyable = m_diffStale || SelectionCopy(*this, side, side).canCopy();
	const auto itemName = [](const char *what, int source, int target) {
		return QStringLiteral("%1_%2_%3").arg(QLatin1String(what)).arg(source).arg(target);
	};
	for (const CopyItem &item : copies)
	{
		QAction *action = addItem(first, item.text, itemName("paneCopy", item.source, item.target),
			copyable && !m_readOnly[item.target], item.shortcut);
		const int source = item.source;
		const int target = item.target;
		connect(action, &QAction::triggered, this,
			[this, source, target]() { copyCurrentDiff(source, target, false); });
	}
	menu->insertSeparator(first);
	for (const CopyItem &item : copies)
	{
		QAction *action = addItem(first, item.lines, itemName("paneCopyLines", item.source, item.target),
			copyable && !m_readOnly[item.target], QKeySequence());
		const int source = item.source;
		const int target = item.target;
		connect(action, &QAction::triggered, this,
			[this, source, target]() { copyLines(source, target); });
	}
	menu->insertSeparator(first);

	// OnUpdateSelDiffCopyFirst and the others
	const bool inDiff = m_current >= 0
		|| activeDiffAtLine(m_panes[side]->textCursor().blockNumber()) >= 0;
	const auto addToClipboard = [&](const QString &text, int pane, Qt::Key key) {
		QAction *action = addItem(first, text, QStringLiteral("paneDiffToClipboard_%1").arg(pane),
			inDiff, QKeySequence(Qt::CTRL | key));
		connect(action, &QAction::triggered, this,
			[this, pane]() { copySelectedDiffToClipboard(pane); });
	};
	addToClipboard(tr("Copy Selected Diff (Left) to Clipboard"), 0, Qt::Key_1);
	if (threeWay)
	{
		addToClipboard(tr("Copy Selected Diff (Middle) to Clipboard"), 1, Qt::Key_2);
		addToClipboard(tr("Copy Selected Diff (Right) to Clipboard"), 2, Qt::Key_3);
	}
	else
	{
		addToClipboard(tr("Copy Selected Diff (Right) to Clipboard"), 1, Qt::Key_2);
	}
	menu->insertSeparator(first);

	QAction *lineDiff = addItem(first, tr("Select Line &Difference"),
		QStringLiteral("paneSelectLineDiff"), !m_diffStale, QKeySequence(Qt::Key_F4));
	connect(lineDiff, &QAction::triggered, this, [this]() { selectLineDiff(false); });

	auto *filters = new QMenu(tr("Add to &Filters"), menu);
	QAction *display = filters->addAction(tr("Add to &Display Filter"));
	display->setObjectName(QStringLiteral("addToDisplayFilter"));
	connect(display, &QAction::triggered, this,
		[this, side]() { addSelectionToDisplayFilter(side); });
	// OnUpdateAddToLineFilters and OnUpdateAddToSubstitutionFilters
	QAction *lineFilter = filters->addAction(tr("Add to &Line Filters"));
	lineFilter->setObjectName(QStringLiteral("addToLineFilters"));
	lineFilter->setEnabled(m_panes[side]->textCursor().hasSelection() && !threeWay && !m_diffStale);
	connect(lineFilter, &QAction::triggered, this,
		[this, side]() { addSelectionToLineFilters(side); });
	QAction *substitution = filters->addAction(tr("Add to Substitution &Filters"));
	substitution->setObjectName(QStringLiteral("addToSubstitutionFilters"));
	substitution->setEnabled(!threeWay && !m_diffStale);
	connect(substitution, &QAction::triggered, this,
		[this, side]() { addLineDiffToSubstitutionFilters(side); });
	menu->insertMenu(first, filters);
	menu->insertSeparator(first);

	// Undo and Redo are those of the comparison (OnEditUndo), not of the
	// pane's document alone
	const QTextDocument *doc = m_panes[side]->document();
	for (QAction *action : menu->actions())
	{
		const bool undo = action->objectName() == QStringLiteral("edit-undo");
		if (!undo && action->objectName() != QStringLiteral("edit-redo"))
			continue;
		QObject::disconnect(action, &QAction::triggered, nullptr, nullptr);
		connect(action, &QAction::triggered, this, [this, undo]() {
			if (undo)
				undoActive();
			else
				redoActive();
		});
		action->setEnabled(undo ? !m_undoOrder.isEmpty() || doc->isUndoAvailable()
			: !m_redoOrder.isEmpty() || doc->isRedoAvailable());
	}

	menu->addSeparator();
	QAction *goTo = addItem(nullptr, tr("&Go to..."), QStringLiteral("paneGoTo"), true,
		goToShortcut());
	connect(goTo, &QAction::triggered, this, [this, side]() { showGoTo(side); });

	// upstream's Open submenu; of it, the external editor of Options >
	// System (OnOpenFileWithEditor)
	menu->addSeparator();
	QMenu *open = menu->addMenu(tr("Op&en"));
	QAction *withEditor = open->addAction(tr("With &External Editor"));
	withEditor->setObjectName(QStringLiteral("paneOpenWithEditor"));
	withEditor->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_E));
	withEditor->setShortcutVisibleInContextMenu(true);
	withEditor->setEnabled(!m_sides[side].path.isEmpty());
	connect(withEditor, &QAction::triggered, this, [this, side]() { openWithExternalEditor(side); });
}

void FileCompareView::openWithExternalEditor(int side)
{
	if (side < 0 || side >= m_paneCount)
		side = m_activePane;
	const QString path = m_sides[side].path;
	if (path.isEmpty())
		return;
	// the file's line at the cursor (ComputeRealLine, from 1)
	const int line = realLineOfView(side, m_panes[side]->textCursor().blockNumber()) + 1;
	lm::openInExternalEditor(this, path, line);
}

bool FileCompareView::lineHiddenForTest(int viewLine) const
{
	return m_panes[0]->isLineHidden(viewLine);
}

QStringList FileCompareView::shownLinesForTest(int side) const
{
	QStringList lines;
	for (QTextBlock block = m_panes[side]->document()->begin(); block.isValid();
		block = block.next())
		if (block.isVisible() && !isGhostBlock(block))
			lines.append(block.text());
	return lines;
}

/** The lines of the location pane are the lines that show: a view line
    from one, and one from a view line. */
int FileCompareView::viewLineOfShown(int shownLine) const
{
	if (m_shownBefore.empty())
		return shownLine;
	const auto it = std::upper_bound(m_shownBefore.begin(), m_shownBefore.end(), shownLine);
	return qMax(0, static_cast<int>(it - m_shownBefore.begin()) - 1);
}

int FileCompareView::shownLineOfView(int viewLine) const
{
	if (m_shownBefore.empty())
		return viewLine;
	return m_shownBefore[qBound(0, viewLine, static_cast<int>(m_shownBefore.size()) - 1)];
}

/** What the panes scroll by and the location pane counts: the lines that
    show, or with Wrap Lines their rows (upstream's sub-lines,
    GetSubLineIndex). */
int FileCompareView::scrollRowOfView(int viewLine) const
{
	if (m_rowBefore.empty())
		return shownLineOfView(viewLine);
	return m_rowBefore[qBound(0, viewLine, static_cast<int>(m_rowBefore.size()) - 1)];
}

int FileCompareView::viewOfScrollRow(int row) const
{
	if (m_rowBefore.empty())
		return viewLineOfShown(row);
	const auto it = std::upper_bound(m_rowBefore.begin(), m_rowBefore.end(), row);
	return qMax(0, static_cast<int>(it - m_rowBefore.begin()) - 1);
}

int FileCompareView::scrollRowsOfView(int viewLine) const
{
	return scrollRowOfView(viewLine + 1) - scrollRowOfView(viewLine);
}

int FileCompareView::scrollRowCount() const
{
	if (!m_rowBefore.empty())
		return m_rowBefore.back();
	if (!m_shownBefore.empty())
		return m_shownBefore.back();
	return m_panes[0]->document()->blockCount();
}

/** The file's line at a view line (ComputeRealLine): a filler line stands
    for the file's next line. Upstream gives the filler after a file's
    end the line past it, a line the file does not have ("Go to Line 101"
    over a file of 100); here it is the file's last line. */
int FileCompareView::realLineOfView(int side, int viewLine) const
{
	const QList<int> &numbers = m_lineNumbers[side];
	for (int v = qMax(0, viewLine); v < numbers.size(); ++v)
		if (numbers[v] > 0)
			return numbers[v] - 1;
	return qMax(0, static_cast<int>(m_realToView[side].size()) - 1);
}

/** WinMerge's GotoLine: a line of a file, a real one or a line of the
    views, in the middle of the panes, and the cursor on it in every pane,
    with no selection but in the file's own pane when its anchor is to
    stay (Shift held), which becomes the active pane. */
void FileCompareView::gotoLine(int line, bool realLine, int pane, bool moveAnchor)
{
	if (pane < 0 || pane >= m_paneCount)
		return;
	int viewLine = line;
	if (realLine)
	{
		const int count = static_cast<int>(m_realToView[pane].size());
		viewLine = count > 0 ? m_realToView[pane][qBound(0, line, count - 1)] : 0;
	}
	const int top = qMax(0, scrollRowOfView(viewLine) - m_panes[pane]->visibleLineCount() / 2);
	m_syncing = true;
	for (int p = 0; p < m_paneCount; ++p)
	{
		DiffTextEdit *edit = m_panes[p];
		edit->verticalScrollBar()->setValue(top);
		const QTextBlock block = edit->document()->findBlockByNumber(
			qBound(0, viewLine, edit->document()->blockCount() - 1));
		QTextCursor cursor = edit->textCursor();
		cursor.setPosition(block.position(), moveAnchor || p != pane
			? QTextCursor::MoveAnchor : QTextCursor::KeepAnchor);
		edit->setTextCursor(cursor);
	}
	m_syncing = false;
	m_activePane = pane;
	m_panes[pane]->setFocus();
	updateHeaderStyles();
}

/** The location pane's press and drag (CLocationView::OnMouseMove): a line
    of it in the middle of the panes, their scroll range keeping it in. */
void FileCompareView::centerShownLine(int shownLine)
{
	m_panes[0]->verticalScrollBar()->setValue(
		qMax(0, shownLine - m_panes[0]->visibleLineCount() / 2));
}

QKeySequence FileCompareView::goToShortcut()
{
#ifdef Q_OS_MACOS
	return QKeySequence(Qt::META | Qt::Key_G);
#else
	return QKeySequence(Qt::CTRL | Qt::Key_G);
#endif
}

/** Upstream's location pane menu (CLocationView::OnContextMenu over its
    IDR_POPUP_LOCATIONBAR), and what its items do. */
void FileCompareView::showLocationMenu(const QPoint &globalPos, int side, int line)
{
	QMenu menu(this);
	// "Go to Diff" becomes "Go to Line" and the line under the pointer, of
	// the file whose bar it is over (the first one between the bars); off
	// the bars' height it has no number and is grey
	const int realLine = side >= 0 && side < m_paneCount
		? realLineOfView(side, viewOfScrollRow(line)) : -1;
	QAction *gotoLineAction = menu.addAction(tr("G&o to Line %1")
		.arg(realLine >= 0 ? QString::number(realLine + 1) : QString()));
	gotoLineAction->setObjectName(QStringLiteral("locationGotoLine"));
	gotoLineAction->setEnabled(realLine >= 0);
	QAction *gotoAction = menu.addAction(tr("&Go to..."));
	gotoAction->setObjectName(QStringLiteral("locationGoto"));
	gotoAction->setShortcut(goToShortcut());
	// upstream finds a definition with its Tree-sitter parsers, which are
	// not here (and its own item in this menu has no handler)
	QAction *definitionAction = menu.addAction(tr("Go to &Definition"));
	definitionAction->setObjectName(QStringLiteral("locationGotoDefinition"));
	definitionAction->setShortcut(QKeySequence(Qt::Key_F12));
	definitionAction->setEnabled(false);
	menu.addSeparator();
	QAction *moveCursorAction = menu.addAction(tr("Move Cursor on &Click"));
	moveCursorAction->setObjectName(QStringLiteral("locationMoveCursor"));
	moveCursorAction->setCheckable(true);
	moveCursorAction->setChecked(LocationPane::moveCursorOnClick());
	menu.addSeparator();
	COptionsMgr *mgr = GetOptionsMgr();
	const bool moved = mgr != nullptr && mgr->GetBool(OPT_CMP_MOVED_BLOCKS);
	auto *movedGroup = new QActionGroup(&menu);
	QAction *noMovedAction = menu.addAction(tr("&No Moved Blocks"));
	noMovedAction->setObjectName(QStringLiteral("locationNoMovedBlocks"));
	QAction *allMovedAction = menu.addAction(tr("&All Moved Blocks"));
	allMovedAction->setObjectName(QStringLiteral("locationAllMovedBlocks"));
	for (QAction *action : { noMovedAction, allMovedAction })
	{
		action->setCheckable(true);
		movedGroup->addAction(action);
	}
	noMovedAction->setChecked(!moved);
	allMovedAction->setChecked(moved);

	QAction *chosen = LocationPane::execMenu(&menu, globalPos);
	if (chosen == nullptr)
		return;
	if (chosen == gotoLineAction)
		gotoLine(realLine, true, side, true);
	else if (chosen == gotoAction)
		showGoTo(0); // upstream opens it from the first file's view
	else if (chosen == moveCursorAction)
		LocationPane::setMoveCursorOnClick(!LocationPane::moveCursorOnClick());
	else if (chosen == noMovedAction)
		setMovedBlocks(false);
	else if (chosen == allMovedAction)
		setMovedBlocks(true);
}

/** "No Moved Blocks" and "All Moved Blocks" (CMergeDoc::SetDetectMovedBlocks):
    moved blocks are looked for, or not, from now on, and this comparison
    is made again. */
void FileCompareView::setMovedBlocks(bool detect)
{
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr || mgr->GetBool(OPT_CMP_MOVED_BLOCKS) == detect)
		return;
	mgr->SaveOption(OPT_CMP_MOVED_BLOCKS, detect);
	recompare();
}

/** WinMerge's Go To (CMergeEditView::OnWMGoto): the dialog opens on the
    pane's line and file, and goes to a line of the file chosen or to a
    difference by its place in the list, every difference counted. */
void FileCompareView::showGoTo(int fromPane)
{
	if (fromPane < 0 || fromPane >= m_paneCount)
		fromPane = m_activePane;
	int lastLine[3] = { -1, -1, -1 }; // the last real line of each file
	for (int p = 0; p < m_paneCount; ++p)
		lastLine[p] = static_cast<int>(m_realToView[p].size()) - 1;
	const bool twoWay = m_paneCount < 3;
	GoToDialog dialog(this);
	dialog.init(QString::number(realLineOfView(fromPane,
			m_panes[fromPane]->textCursor().blockNumber()) + 1),
		twoWay ? (fromPane == 1 ? 2 : 0) : fromPane, m_paneCount,
		{ lastLine[0] + 1, twoWay ? -1 : lastLine[1] + 1,
			twoWay ? lastLine[1] + 1 : lastLine[2] + 1 },
		m_diffCount);
	if (!GoToDialog::run(&dialog))
		return;
	const int number = dialog.number() - 1;
	if (dialog.goesToLine())
	{
		const int pane = twoWay ? (dialog.file() == 2 ? 1 : 0) : dialog.file();
		const bool shift = QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier;
		gotoLine(qBound(0, number, qMax(0, lastLine[pane])), true, pane, !shift);
	}
	else
	{
		// by the number the status bar gives it, the ignored ones not
		// counted (DiffList::GetDiffFromSignificantIndex)
		int significant = 0;
		for (int b = 0; b < static_cast<int>(m_blocks.size()); ++b)
		{
			if (m_blocks[b].trivial)
				continue;
			if (significant++ == number)
			{
				gotoDiff(b, true);
				break;
			}
		}
	}
}

QString FileCompareView::statusTextForTest() const
{
	return m_status->text();
}

/** A pane scrolled vertically, whatever moved it: the other panes follow
    it, as WinMerge's UpdateSiblingScrollPos has them, and the location
    pane's marker shows where the first pane now is, as the view itself
    tells WinMerge's location pane (UpdateLocationViewPosition). */
void FileCompareView::paneScrolled(int pane)
{
	syncScroll(pane, m_panes[pane]->verticalScrollBar()->value());
	if (pane == 0)
		updateLocationViewport();
}

void FileCompareView::syncScroll(int pane, int value)
{
	if (m_syncing)
		return;
	m_syncing = true;
	for (int i = 0; i < m_paneCount; ++i)
	{
		if (i != pane)
			m_panes[i]->verticalScrollBar()->setValue(value);
	}
	if (m_wrapLines)
	{
		// the rows to the pixel of the pane scrolled (Qt's offset in a
		// wrapped line keeps a fraction that depends on the way there)
		const int line = m_panes[pane]->firstVisibleLine();
		const int above = m_panes[pane]->pixelsAboveTop();
		for (int i = 0; i < m_paneCount; ++i)
		{
			if (i == pane || m_panes[i]->firstVisibleLine() != line)
				continue;
			const int off = above - m_panes[i]->pixelsAboveTop();
			if (off != 0 && qAbs(off) <= 2)
				m_panes[i]->nudgeTop(off);
		}
	}
	m_syncing = false;
}

void FileCompareView::syncHScroll(int pane, int value)
{
	if (m_syncing)
		return;
	m_syncing = true;
	for (int i = 0; i < m_paneCount; ++i)
	{
		if (i != pane)
			m_panes[i]->horizontalScrollBar()->setValue(value);
	}
	m_syncing = false;
}
