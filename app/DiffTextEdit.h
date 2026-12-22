// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <QColor>
#include <QHash>
#include <QList>
#include <QPlainTextEdit>
#include <QStringList>
#include <QTextEdit>
#include <QTextBlock>

/**
 * Marks a visual filler ("ghost") line inserted to keep the compare panes
 * aligned line-by-line, like WinMerge's empty lines. A flagged block
 * counts as a ghost only while it stays empty: typing on it turns it back
 * into real content until the next recompare rebuilds the alignment.
 */
class GhostBlockData : public QTextBlockUserData
{
};

inline bool isGhostBlock(const QTextBlock &block)
{
	return block.userData() != nullptr && block.length() <= 1;
}

class PaddedDocumentLayout;

/**
 * QPlainTextEdit with a line-number gutter. The gutter background can be
 * tinted per line to mirror the diff highlighting, and the numbering can
 * be remapped so ghost lines show no number.
 *
 * View lines can be hidden, WinMerge's LF_INVISIBLE lines of a view with
 * "hide lines" on (the display filter of the file window). As in its
 * editor, a hidden line is left out of what is copied and stays when a
 * selection that spans it is typed over, cut or deleted. The cursor does
 * not rest in one: only a selection's end does, in the hidden lines the
 * text ends with.
 */
class DiffTextEdit : public QPlainTextEdit
{
	Q_OBJECT
public:
	explicit DiffTextEdit(QWidget *parent = nullptr);

	void setGutterLineColors(const QHash<int, QColor> &colors);
	/** A drag and drop of text is landing in the pane (WinMerge's
	    CE_ACTION_DRAGDROP, an edit the automatic rescan follows at once). */
	bool inTextDrop() const { return m_inTextDrop; }

	/** The pane's highlights (the differences, line and word), under
	    which the markers' stretches are drawn: upstream draws the markers
	    over the differences' colors, the selection over both. They are
	    worked out for the lines on screen only, as upstream draws them
	    line by line. */
	void setHighlightSelections(const QList<QTextEdit::ExtraSelection> &selections);
	/** What the markers mark on screen, and in which colors, in the
	    order they are drawn (for tests). */
	QStringList markedTextsForTest() const;
	QList<QColor> markedColorsForTest() const;
	/** The margin's color of each row a difference colors, and the
	    differences' own selections (for tests). */
	QHash<int, QColor> gutterLineColorsForTest() const { return m_lineColors; }
	QList<QTextEdit::ExtraSelection> highlightSelectionsForTest() const { return m_baseSelections; }

	/** numbers[viewLine] = 1-based real line number, or -1 for ghost
	    lines (no number drawn). Empty list falls back to 1:1 numbering. */
	void setLineNumbers(const QList<int> &numbers);

	/** A thin vertical mark at a text position: the insertion point of
	    text that exists only on the other side, WinMerge's zero-width
	    "deleted" block (issue #6). column is UTF-16, within the line. */
	struct InsertionMarker
	{
		int viewLine = 0;
		int column = 0;
		QColor color;
	};
	void setInsertionMarkers(const QList<InsertionMarker> &markers);

	/** Called with the view line on double-click, before the default
	    word selection (the compare view selects the difference there,
	    like WinMerge's OnLButtonDblClk). */
	void setDoubleClickHook(std::function<void(int viewLine)> hook)
	{
		m_doubleClickHook = std::move(hook);
	}

	/** Called when the left mouse button is released over the text, after
	    the cursor has moved (the compare view lets go of the current
	    difference there, like WinMerge's OnLButtonUp). */
	void setMouseReleaseHook(std::function<void()> hook)
	{
		m_mouseReleaseHook = std::move(hook);
	}

	/** Called when a local file is dropped or pasted onto the pane; the
	    compare view loads it into this side instead of inserting the
	    URL as text, like WinMerge. */
	void setFileDropHook(std::function<void(const QString &path)> hook)
	{
		m_fileDropHook = std::move(hook);
	}

	/** Called with the pane's context menu before it is shown, for the
	    compare view to put its own items in. */
	void setContextMenuHook(std::function<void(QMenu *menu)> hook)
	{
		m_contextMenuHook = std::move(hook);
	}

	/** What is handed the pane's context menu in place of opening it (for
	    tests: a menu on screen lasts only while the application is the
	    one in front). */
	static void setContextMenuPresenterForTest(std::function<void(QMenu *menu)> presenter);
	/** Open a menu the way the pane's is opened. */
	static void presentMenu(QMenu *menu, const QPoint &globalPos);

	/** WinMerge's View Whitespace (CCrystalTextView::SetViewTabs): a
	    tab's and a space's glyph over them, as the text is painted. */
	void setViewWhitespace(bool on);
	/** CCrystalTextView::SetGhostLineStyle: 1 hatches the ghost lines
	    (Colors > Differences' "Hatch deleted lines"), 0 leaves them plain,
	    as the pane starts. */
	void setGhostLineStyle(int style);
	int ghostLineStyle() const { return m_ghostLineStyle; }
	/** View EOL (SetViewEols): the glyph a line's ending shows as, from
	    this function, none where it gives an empty text; without a
	    function, none at all. */
	void setEolGlyphs(std::function<QString(const QTextBlock &block)> glyphOf);
	/** Each line's own line break (GetTextBufferEol), which a marker's
	    expression over several lines is matched across; LF when none
	    is given. */
	void setLineEols(std::function<QString(const QTextBlock &block)> eolOf);

	/** Hide the view lines whose entry is true and show the others; an
	    empty list shows every line. */
	void setHiddenLines(const QList<bool> &hidden);
	bool hasHiddenLines() const { return m_hasHiddenLines; }
	bool isLineHidden(int viewLine) const;
	/** Whether a hidden line lies between two positions. */
	bool rangeSpansHiddenLine(int from, int to) const { return spansHiddenLine(from, to); }
	/** Where a shown line ends in the viewport, -1 for a hidden one (for
	    tests of what is drawn under it). */
	int lineBottomForTest(int viewLine) const;
	/** How far the viewport is moved up over a blank row (for tests). */
	int rowShiftForTest() const { return m_rowShift; }
	/** Remove the text between two positions the way upstream's editor
	    does around hidden lines (CCrystalTextBuffer::DeleteText): every
	    stretch of visible lines goes on its own and the hidden lines
	    between them stay. One undo step. */
	void removeKeepingHidden(int from, int to);

	/** The tabs of WinMerge's Editor page: the columns a tab takes
	    (CCrystalTextView::SetTabSize, 1 to 64), and whether the Tab key
	    inserts a tab or spaces (CCrystalTextBuffer::SetInsertTabs). */
	void setTabSize(int tabSize);
	int tabSize() const { return m_tabSize; }
	void setInsertTabs(bool insertTabs) { m_insertTabs = insertTabs; }
	/** What WinMerge's auto-indent (CCrystalEditView::OnEditOperation)
	    follows, from the flags of the pane's syntax type
	    (CCrystalTextView::GetFlags): SRCOPT_AUTOINDENT keeps the
	    indentation, SRCOPT_BRACEANSI and SRCOPT_BRACEGNU add the brackets'
	    rules. Asked for at each key; without a hook the indentation is
	    kept with no brackets' rules, as for plain text. */
	struct IndentRules
	{
		bool autoIndent = true;
		bool braceAnsi = false;
		bool braceGnu = false;
	};
	void setIndentRulesHook(std::function<IndentRules()> hook)
	{
		m_indentRulesHook = std::move(hook);
	}
	/** CCrystalTextView::CalculateActualOffset: the column a position of
	    a line is at on screen, from 0, a tab going on to the next tab
	    stop, a control character taking three columns and a character
	    wider than one and a half taking two. */
	int actualOffset(const QTextBlock &block, int positionInBlock) const;

	/** WinMerge's Wrap Lines (CCrystalTextView::SetWordWrapping): the
	    lines wrap at the pane's width instead of going on sideways. */
	void setWrapLines(bool on);
	bool wrapLines() const { return m_wrapLines; }
	/** The rows a line takes at the pane's width (laid out now if it was
	    not yet), without the blank rows under it. */
	int naturalRows(const QTextBlock &block) const;
	/** CMergeEditView::GetEmptySubLines: blank rows under each view line
	    (rows[viewLine]), for a line to take as many rows as on the side
	    where it wraps the most; an empty list takes them all away. */
	void setPaddingRows(const QList<int> &rows);
	int paddingRows(int viewLine) const;
	/** The pixels of the line at the top that are above the pane's top. */
	int pixelsAboveTop() const;
	/** Move what shows up by some pixels more: Qt leaves a wrapped line's
	    row a fraction of a pixel off by how it was scrolled to, which the
	    compare view evens out with the pane scrolled. */
	void nudgeTop(int pixels);

	int gutterWidth() const;
	void paintGutter(QPaintEvent *event);

	int firstVisibleLine() const;
	int visibleLineCount() const;
	/** Upstream's IsDiffVisible: the shown lines from first to last are
	    all on screen, and take less than the screen. */
	bool linesOnScreen(int first, int last) const;

signals:
	/** The view changed size, and with it the lines that fit in it. */
	void resized();

protected:
	bool event(QEvent *event) override;
	void changeEvent(QEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	void scrollContentsBy(int dx, int dy) override;
	void paintWhitespace(QPaintEvent *event);
	void paintGhostHatch(QPaintEvent *event);
	void mouseDoubleClickEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void inputMethodEvent(QInputMethodEvent *event) override;
	void contextMenuEvent(QContextMenuEvent *event) override;
	void dragMoveEvent(QDragMoveEvent *event) override;
	void dropEvent(QDropEvent *event) override;
	QMimeData *createMimeDataFromSelection() const override;
	bool canInsertFromMimeData(const QMimeData *source) const override;
	void insertFromMimeData(const QMimeData *source) override;

private slots:
	void updateGutterWidth();
	void updateGutter(const QRect &rect, int dy);
	void keepCursorOnShownLine();
	/** The markers again, for the lines on screen: when they are others
	    (a scroll), or whatever they are (forced). */
	void refreshMarkers(bool force);
	void scheduleMarkerRefresh();

private:
	bool spansHiddenLine(int from, int to) const;
	QList<QTextEdit::ExtraSelection> markerSelections();
	bool endsShownStretch(const QTextBlock &block) const;
	bool selectionSpansHiddenLine() const;
	void removeSelectionKeepingHidden();
	/** CCrystalEditView::OnEditTab and OnEditUntab, the Tab and Shift+Tab
	    keys. */
	void editTab();
	void editUntab();
	IndentRules indentRules() const;
	/** CCrystalEditView::OnEditOperation's auto-indent, once Enter has
	    started a line: the whitespace the line before it starts with, a
	    level more when that line ends in an opening bracket and, with
	    GNU's rules, a level less when it is a closing one alone. */
	void autoIndent(const IndentRules &rules);
	/** The same once a bracket is typed: a closing one alone on its line
	    goes back a level and, with GNU's rules, an opening one alone on
	    its line goes in a level. */
	void bracketIndent(QChar typed, const IndentRules &rules);
	/** The whitespace before a position of a line that takes its
	    indentation back a level, to the tab stop before its column. The
	    levels go by the columns: upstream counts the indentation's
	    characters, which a tab among them puts out of step, and goes back
	    by the distance to the next tab stop, 5 spaces going back to 2
	    with a tab size of 4. */
	int unindentCount(const QTextBlock &block, int pos) const;
	/** The lines a selection over more than one line indents or
	    unindents, and where it ends once they are done. */
	struct TabifyRange
	{
		int firstLine = 0;
		int lastLine = -1;
		int endLine = 0;
		bool endsAtLineEnd = false;
	};
	TabifyRange tabifyRange(const QTextCursor &cursor) const;
	void selectTabified(const TabifyRange &range);
	void applyTabStops();
	/** CCrystalTextView::GetCharCellCountFromChar, for a character with
	    what combines with it. */
	int cellCount(const QString &grapheme) const;

	/** The background a view line's difference paints it in, none for a
	    line no difference colors (for its blank rows). */
	QBrush lineBackground(const QTextBlock &block) const;
	/** Qt shows a line from its first row when the top row is one of its
	    blank ones: the viewport goes up by the rows above, under the
	    pane's top, for the top row to be the one scrolled to. */
	void updateRowShift();
	void applyRowShift(int shift);
	/** The scroll range with the blank rows counted in the rows of the
	    last screen, as upstream's GetSubLineCount counts them. */
	void fitScrollRange();

	QWidget *m_gutter;
	PaddedDocumentLayout *m_layout = nullptr;
	bool m_wrapLines = false;
	int m_rowShift = 0;        // pixels the viewport is moved up
	bool m_shifting = false;   // while the viewport is moved
	bool m_fittingRange = false;
	int m_tabSize = 4;
	bool m_insertTabs = true;
	bool m_autoIndenting = false; // while the key auto-indent follows is handled
	std::function<IndentRules()> m_indentRulesHook;
	bool m_hasHiddenLines = false;
	bool m_inTextDrop = false;
	bool m_movingCursor = false;
	int m_lastCursorPosition = 0;
	std::function<void(QMenu *)> m_contextMenuHook;
	bool m_viewWhitespace = false;
	int m_ghostLineStyle = 0;
	std::function<QString(const QTextBlock &)> m_eolGlyphOf;
	std::function<QString(const QTextBlock &)> m_lineEolOf;
	QHash<int, QColor> m_lineColors;
	QList<int> m_lineNumbers;
	QList<InsertionMarker> m_markers;
	QList<QTextEdit::ExtraSelection> m_baseSelections;
	QList<QTextEdit::ExtraSelection> m_markerSelections;
	int m_markerFirst = -1; // the first line the marker was worked out for
	bool m_markerRefreshPending = false;
	// the selection as last seen, from its start to its end (upstream's
	// GetSelection): a new one takes the double click's highlight away
	QPair<int, int> m_lastSelection{ 0, 0 };
	void noteSelection();
	std::function<void(int)> m_doubleClickHook;
	std::function<void()> m_mouseReleaseHook;
	std::function<void(const QString &)> m_fileDropHook;
};
