// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <memory>
#include <QElapsedTimer>
#include <QHash>
#include <QKeySequence>
#include <QSet>
#include <QStringList>
#include <QTextDocument>
#include <QWidget>
#include <vector>

#include "FileOps.h"

namespace LangServices { struct TextDefinition; }

class QAction;
class QCheckBox;
class QLabel;
class QLineEdit;
class QMenu;
class QPlainTextEdit;
class QTimer;
class QTextBlock;
class QTextBlockFormat;
class QTextCursor;
class QVBoxLayout;
class DiffTextEdit;
namespace lm { struct ReportContext; }
class DisplayFilterBar;
class FilepathEdit;
class LineFilterHelper;
class LocationPane;
class PaneSearch;
class SyntaxHighlighter;
struct DIFFOPTIONS;

/**
 * File comparison and merge view for 2 or 3 files: editable side-by-side
 * panes driven by the engine's CDiffWrapper. Supports difference
 * navigation, copying diff blocks between sides (undoable; into the
 * middle pane in 3-way mode), free editing with recompare, and saving
 * with the original encoding/EOL preserved. A display filter, typed in
 * the filter bar or added from a pane's context menu, hides the lines
 * it does not find.
 */
class FileCompareView : public QWidget
{
	Q_OBJECT
public:
	explicit FileCompareView(QWidget *parent = nullptr);
	~FileCompareView() override;

	/** Load 2 or 3 files and run the initial comparison; an empty path is
	    an untitled, empty pane. */
	bool compare(const QStringList &paths, QString *error);

	/** Open an empty, editable 2-way comparison (WinMerge's File > New):
	    paste or type text on both sides and recompare; saving asks for
	    a file name. */
	void startBlank();

	/** Tab title: file names, or the untitled captions. */
	QString tabTitle() const;

	/** Sides with unsaved changes (for the closing dialog). */
	QList<int> modifiedSideIndexes() const;
	/** Display name of a side: its path, or the untitled caption. */
	QString sideLabel(int side) const;
	/** Save one side (untitled sides ask for a name). */
	bool saveSideAt(int side, QString *error);
	bool compare(const QString &leftPath, const QString &rightPath, QString *error)
	{
		return compare(QStringList{ leftPath, rightPath }, error);
	}

	bool isModified() const;
	int diffCount() const { return m_diffCount; }
	/** CMergeDoc::GenerateReport: the comparison's part of a report page,
	    the lines as the panes show them (FileReport.cpp). */
	bool generateReport(lm::ReportContext &context);
	/** The differences the compare options ignore (shown in their own
	    color, skipped by the navigation). */
	int ignoredDiffCount() const
	{
		int count = 0;
		for (const Block &block : m_blocks)
			if (block.trivial)
				++count;
		return count;
	}
	/** Some pane's file is in another encoding than the first one's
	    (Unicode form, code page or BOM), as WinMerge's Rescan checks for
	    "Ignore codepage differences". */
	bool encodingsDiffer() const;
	int paneCount() const { return m_paneCount; }
	QStringList paths() const;
	/** Top view line of the first pane (for tests). */
	int firstVisibleViewLine() const;
	/** The view line the pane's cursor is on, and a way to put it
	    there (for tests). */
	int cursorViewLineForTest(int side) const;
	void setCursorViewLineForTest(int side, int viewLine);
	/** Select a pane's text from a view line's character to another's,
	    the pane becoming the active one (for tests). */
	void selectForTest(int side, int fromLine, int fromChar, int toLine, int toChar);
	/** Select everything in one pane and copy it (for tests). */
	void selectAllAndCopyForTest(int side);
	/** Type text at the start of a view line, as an undoable user edit
	    (for tests). */
	void typeAtForTest(int side, int viewLine, const QString &text);
	/** The side's real content lines, ghosts excluded (for tests). */
	QStringList realLinesForTest(int side) const
	{
		return collectRealLines(side);
	}
	/** The view lines the differences take, ignored and merged ones left
	    out (for tests). */
	QList<int> diffLinesForTest() const;
	/** Zero-length word spans (insertion markers) on one side (for
	    tests). */
	int insertionMarkersForTest(int side) const
	{
		int count = 0;
		for (const WordSpan &span : m_wordSpans)
			if (span.side == side && span.length == 0)
				++count;
		return count;
	}
	/** The differences inside the lines on one side, as (offset in the
	    line, length) pairs (for tests). */
	QList<QPair<int, int>> wordSpansForTest(int side) const
	{
		QList<QPair<int, int>> spans;
		for (const WordSpan &span : m_wordSpans)
			if (span.side == side)
				spans.append({ span.start, span.length });
		return spans;
	}
	/** The differences inside the lines drawn on one side, none with
	    "View line differences" off (for tests). */
	int drawnWordSpansForTest(int side) const { return m_drawnWordSpans[side]; }
	/** Edited since the differences were last worked out (for tests). */
	bool diffStaleForTest() const { return m_diffStale; }
	QString statusTextForTest() const;
	/** Word-level highlights on one side (for tests). */
	int wordSpanCountForTest(int side) const
	{
		int count = 0;
		for (const WordSpan &span : m_wordSpans)
			if (span.side == side)
				++count;
		return count;
	}

	/** Mark sides as read-only before compare(): the pane rejects edits
	    and merge operations refuse to target it. */
	void setReadOnlySides(const QList<bool> &readOnly);
	bool isSideReadOnly(int side) const
	{
		return side >= 0 && side < 3 && m_readOnly[side];
	}

	/** Copy the current difference between explicit panes. Like WinMerge,
	    plain copy stays on the merged spot; pass advance=true for the
	    "copy and advance" variant. */
	void copyCurrentDiff(int sourceSide, int targetSide, bool advance);
	/** Compatibility shim: target is the other side (2-way) or the
	    middle pane (3-way). */
	void copyCurrentDiff(int sourceSide, bool advance = false)
	{
		copyCurrentDiff(sourceSide, mergeTargetFor(sourceSide), advance);
	}
	/** Copy every remaining difference between explicit panes. */
	void copyAllFrom(int sourceSide, int targetSide);
	void copyAllFrom(int sourceSide)
	{
		copyAllFrom(sourceSide, mergeTargetFor(sourceSide));
	}
	/** WinMerge's pane-relative merge commands (MenuIDtoXY): the copy
	    happens between the active pane's neighborhood, so in 3-way the
	    middle pane can push into either side. */
	void copyToRight(bool advance = false);
	void copyToLeft(bool advance = false);
	/** Into the active pane from its neighbor (ID_COPY_FROM_LEFT and
	    ID_COPY_FROM_RIGHT, Alt+Shift+Right and Alt+Shift+Left). */
	void copyFromLeft();
	void copyFromRight();
	/** Upstream's Copy Selected Lines (OnCopyLinesX2Y): the differences'
	    lines the selection takes in, or the cursor's line of the current
	    difference, between explicit panes. */
	void copyLines(int sourceSide, int targetSide);
	/** Copy Selected Diff to Clipboard (SelDiffCopy, Ctrl+1, 2 and 3): one
	    side's text of the current difference, or the one at the cursor. */
	void copySelectedDiffToClipboard(int side);
	/** Select Line Difference (Showlinediff, F4 and Shift+F4): the next or
	    the previous difference inside the lines, selected in every pane. */
	void selectLineDiff(bool reversed);
	/** Whether the differences are up to date, which Select Line Difference
	    needs (OnUpdateSelectLineDiff). */
	bool lineDiffSelectable() const { return !m_diffStale; }
	/** Add to Line Filters (OnAddToLineFilters): a pane's selection. */
	void addSelectionToLineFilters(int side);
	/** Add to Substitution Filters (AddToSubstitutionFilters): the next
	    difference inside the lines, as a pair, after asking. */
	void addLineDiffToSubstitutionFilters(int side);
	void copyAllToRight();
	void copyAllToLeft();
	/** Merge > Auto Merge enabled (CMergeEditView::OnUpdateAutoMerge):
	    three panes, nothing modified, not merged yet, the active pane
	    editable. */
	bool canAutoMerge() const;
	/** OnAutoMerge: into the active pane. */
	void autoMergeActive();
	/** CMergeDoc::DoAutoMerge, WinMerge's classic path (no merge result
	    pane): into pane dst, the base being 2 - dst, every difference only
	    one side changed taken from that side; the conflicts stay. */
	void autoMerge(int dst);
	void gotoNextDiff();
	void gotoPrevDiff();
	void gotoFirstDiff();
	void gotoLastDiff();
	/** Scroll horizontally to the first word-level difference of the
	    current block (the "scroll to first inline difference" option). */
	void scrollToFirstInlineDiff();
	/** Swap the outer panes (and reload both sides). */
	void swapSides();
	void undoActive();
	void redoActive();
	/** Select the difference under the active pane's cursor (Alt+Enter,
	    upstream's ID_CURDIFF). */
	void selectDiffAtCursor();
	/** Move the focus to the next pane (F6, upstream's ID_NEXT_PANE). */
	void focusNextPane();
	void zoomIn();
	void zoomOut();
	void zoomReset();
	/** Edit > Find... and Edit > Replace..., for the active pane: upstream's
	    dialogs (CFindTextDlg, CEditReplaceDlg), each pane with its own. */
	void showFind();
	void showReplace();
	/** Edit > Marker..., from the active pane (OnEditMark). */
	void showMarker();
	/** F3 and its Shift and Ctrl variants (OnEditRepeat), in the active
	    pane. */
	void findRepeat(bool control, bool shift);
	/** Replace is for an editable pane only (OnUpdateEditReplace). */
	bool activePaneEditable() const;
	/** WinMerge's Go To dialog (CMergeEditView::OnWMGoto), opened from a
	    pane, the active one when none is given: a line of a file, or a
	    difference by its number. */
	void showGoTo(int fromPane = -1);
	/** Open > With External Editor (Ctrl+Alt+E, OnOpenFileWithEditor): a
	    pane's file, the active one's by default, in the editor of Options >
	    System, at the cursor's line. */
	void openWithExternalEditor(int side = -1);
	/** Go to's shortcut, upstream's Ctrl+G; on the Mac the Control key,
	    as Command+G finds the next match there. */
	static QKeySequence goToShortcut();
	void recompare();
	/** Recompare asked for by the user (F5, the Recompare button),
	    followed by rescanned(): WinMerge's OnRefresh, which reports
	    identical files. */
	void refreshByUser();
	/** CMergeDoc::FlushAndRescan: the differences worked out again from
	    the text as it is, followed by rescanned() for the identical files
	    message. Unlike Recompare, no check for files changed elsewhere. */
	void rescan();
	/** The differences inside the lines shown or not, as "View line
	    differences" now says (WinMerge's views read it as they paint). */
	void refreshLineDifferences();
	/** The highlighting as the options have it now (WinMerge's
	    CMergeEditView::RefreshOptions sets each view's text type again). */
	void refreshSyntaxHighlighting();
	/** WinMerge's syntax type "Auto Syntax" (SYNTAX_TYPE_AUTO). */
	static constexpr int kAutoSyntax = -1;
	/** CMergeEditView::ChangeSyntaxType: the files colored by a syntax type
	    (a LangServices::LanguageId), or by the ones their extensions give
	    (kAutoSyntax); of one pane, or of all (-1); compared again. */
	void setSyntaxType(int type, int pane = -1);
	/** The syntax type a pane is colored by, SRC_PLAIN for none. */
	int syntaxType(int pane) const;
	int activePane() const { return m_activePane; }
	/** The status bar's syntax column of a pane (for tests). */
	QString syntaxLabelForTest(int pane) const;
	/** The tabs as the options have them now: what the Tab key inserts
	    (CMergeEditView::RefreshOptions), and the tab size too, which
	    upstream only sets as the files load (DocumentsLoaded), so that
	    the comparisons open kept the one they had. */
	void refreshEditorOptions();
	/** View Whitespace and View EOL as the options have them now
	    (CMergeEditView::RefreshOptions). */
	void refreshViewOptions();
	/** Convert Line Endings to (OnConvertEolTo): every line of a pane ends
	    so from now on, and the files are compared again when one changed.
	    As upstream's, no step of the undo history. */
	void convertLineEndings(int side, const QString &eol);
	/** The three items of that menu for a pane, the active one if none is
	    given (OnUpdateConvertEolTo); the File menu has them, and a click
	    on the pane's ending in the status bar. */
	void buildConvertEolMenu(QMenu *menu, int side = -1);
	/** CMergeDoc::RefreshOptions: the comparison takes the options as
	    they are, a Yes to the question about line endings going. */
	void refreshDiffOptions() { m_ignoreEol = false; }
	/** MoveOnLoad's SetActivePane: the active pane takes the focus as the
	    comparison opens. */
	void focusActivePane();
	/** CMergeDoc::MoveOnLoad as the command line asks for it: the pane
	    that takes the focus, and the line and the character (from 0) the
	    cursor goes to; -1 leaves either as opening put it. */
	void moveOnLoad(int pane, int line, int character);
	/** The extension the text is colored by, and its comments told by,
	    in place of the files' own (the command line's -fileext). */
	void setFileExtension(const QString &extension);
	/** Where a side is saved in place of its file (the command line's
	    -o); the side goes on with that file once saved. */
	void setSaveAsPath(const QString &path) { m_saveAsPath = path; }
	QString saveAsPath() const { return m_saveAsPath; }
	/** WinMerge's OnFileReload, past its save prompt: every pane is read
	    from disk again (an untitled one emptied), the undo history goes
	    and the cursor returns to the line it was on. Nothing is touched
	    when a file cannot be read. */
	bool reload(QString *error);
	/** The first pane's file that another application changed since it
	    was loaded or saved here (CheckFileChanged); empty when none. */
	QString changedPathOnDisk() const;
	bool saveModified(QString *error);
	/** Header text override for one pane, like WinMerge's display root
	    for files opened out of an archive (the real path stays in use
	    for loading and saving). */
	void setSideCaption(int side, const QString &caption);
	QString sideCaption(int side) const
	{
		return side >= 0 && side < 3 ? m_sides[side].caption : QString();
	}
	/** WinMerge's file description (strDesc): the header and the tab
	    title show it instead of the file name, as "Original File" in a
	    self-compare. */
	void setSideDescription(int side, const QString &description);
	/** The description given to a side, empty when none was
	    (IMergeDoc::GetDescription). */
	QString sideDescription(int side) const;
	/** WinMerge's ChangeFile, which the path bar and a dropped file call:
	    save what was changed (after asking), then open the files again
	    with another one in one pane. */
	bool changeFile(int side, const QString &path, const QString &description);
	/** How the changes are saved before (PromptAndSaveIfNeeded); false
	    cancels. */
	void setSavePrompt(std::function<bool()> prompt) { m_savePrompt = std::move(prompt); }
	/** Ctrl+L: edit the active pane's path in its bar. */
	void editActivePanePath();
	FilepathEdit *headerForTest(int side) const { return m_headers[side]; }

	// --- WinMerge's display filter of the file window: the filter bar
	// (CLineFilterBar) and the filter itself
	// (CMergeDoc::m_displayFilterHelper), a text to find in the lines or a
	// line expression behind "le:". The lines it does not find are hidden
	// in every pane ---

	/** What Ctrl+Shift+L does (CMergeDoc::OnViewDisplayFilterBar): show
	    the bar, the filter in use in its field, and put the keyboard
	    there. */
	void showDisplayFilterBar();
	/** What the View menu item does
	    (CMergeEditFrame::OnViewDisplayFilterBar): show the bar, or close
	    it. The filter stays in use either way. */
	void toggleDisplayFilterBar();
	bool displayFilterBarShown() const { return m_filterBar != nullptr; }
	/** The bar's Apply (CMergeDoc::OnViewDisplayFilterBarApply): the
	    field's filter is the one in use, and the files are compared again
	    as upstream does, which hides the lines. */
	void applyDisplayFilter();
	/** CMergeDoc::SetDisplayLineFilter: the command line's display filter
	    (-displayfilter, -fd), set before the comparison hides the lines. */
	void setDisplayLineFilter(const QString &filter);
	/** CMergeDoc::SyncDisplayLineFilterUI: the bar shown with that filter
	    in its field, applied when it reads; the bar's list keeps it out. */
	void syncDisplayLineFilterUI();
	/** The filter in use, empty when there is none. */
	QString displayFilter() const;
	DisplayFilterBar *displayFilterBarForTest() const { return m_filterBar; }
	/** CMergeDoc::AddToDisplayFilters: the lines must also contain the
	    text; the bar comes up with the filter, which is applied. */
	void addToDisplayFilter(const QString &text);
	/** CMergeEditView::OnAddToDisplayFilters for a pane: its selection
	    when that is within one line, otherwise the word at the cursor. */
	void addSelectionToDisplayFilter(int side);
	/** A pane's context menu with this view's items in it (for tests
	    too). */
	void buildPaneMenu(int side, QMenu *menu);
	/** Whether a view line is hidden, and the texts of the lines a pane
	    shows, ghost lines left out (for tests). */
	bool lineHiddenForTest(int viewLine) const;
	QStringList shownLinesForTest(int side) const;
	int currentDiffForTest() const { return m_current; }
	DiffTextEdit *paneForTest(int side) const { return m_panes[side]; }
	SyntaxHighlighter *highlighterForTest(int side) const { return m_highlighters[side].get(); }
	LocationPane *locationPaneForTest() const { return m_locationPane; }
	int activePaneForTest() const { return m_activePane; }
	PaneSearch *paneSearchForTest(int side) const { return m_search[side]; }
	/** A pane's position in the status bar, and the diff pane's view of
	    its lines (for tests). */
	QString positionTextForTest(int side) const;
	QPlainTextEdit *diffPaneEditForTest(int side) const { return m_diffPaneEdits[side]; }
	/** A pane's encoding and line ending in the status bar, whether its
	    file's lines end in more than one way, and whether this comparison
	    treats line endings as the same (for tests). */
	QString encodingTextForTest(int side) const;
	/** The glyph of a view line's ending, and the status bar's ending as
	    a click takes it (for tests). */
	QString eolGlyphForTest(int side, int viewLine) const;
	QLabel *eolLabelForTest(int side) const { return m_eolLabels[side]; }
	bool mixedEolForTest(int side) const { return m_sides[side].mixedEol; }
	bool ignoresEolForTest() const { return m_ignoreEol; }

signals:
	/** A recompare asked for by the user is about to run: WinMerge's
	    Rescan first checks the files for changes made elsewhere. */
	void aboutToRescan();
	void rescanned();
	void modifiedChanged(bool modified);
	/** A successful save, with the compared paths and the significant
	    difference count (WinMerge's UpdateChangedItem notification). */
	void fileSaved(const QStringList &paths, int significantDiffs);
	void pathsChanged();
	void optionsRequested();

private:
	class LineProvider;
	class PaneLines;
	class SelectionCopy;
	class LineDiffSelection;

	struct Block
	{
		int begin[3];
		int end[3]; // inclusive, real lines; end < begin means "no lines on this side"
		bool trivial;
		int op = 0;            // the engine's OP_* of the difference
		bool resolved = false; // merged in place since the last recompare
		// view coordinates (shared by all panes once ghost-aligned)
		int viewBegin = 0;
		int viewEnd = -1;
	};

	struct WordSpan
	{
		int side;
		int line;      // real line number on this side
		int start;     // UTF-16 offset within the line
		int length;    // UTF-16 length
		int blockIndex;
		bool oneSided; // content exists only on this side
	};

	struct Side
	{
		QString path;
		QString caption;     // user override for the header text
		bool untitledCaption = false; // generated by the view, not a user description
		bool described = false; // the caption names the tab too
		int unicoding = 0;   // ucr::UNICODESET
		int codepage = 65001;
		bool bom = false;
		QString eol = QStringLiteral("\n");
		/** The lines end in more than one way (upstream's
		    CRLFSTYLE::MIXED): each keeps its own ending, those that end
		    otherwise than eol carrying it on their block. */
		bool mixedEol = false;
		bool hadFinalEol = true;
		/** Convert Line Endings's count: the endings lines keep from
		    before the last one go for nothing. */
		int eolConversions = 0;
		bool modified = false;
		lm::FileStamp stamp; // the file as loaded or last saved here
	};

	/** CMergeDoc::m_CurWordDiff: the difference inside the lines Select
	    Line Difference last selected, until the next comparison. */
	struct CurrentWordDiff
	{
		int pane = -1;
		int startChar = -1;
		int startLine = -1;
		int endChar = -1;
		int endLine = -1;
		int diff = -1;
		int wordDiff = -1;
		int wordDiffCount = 0; ///< the inline differences of its block
	};

	enum class SaveResult
	{
		Saved,
		Declined, ///< the user kept another application's newer file
		Failed,
	};

	int mergeTargetFor(int sourceSide) const
	{
		return m_paneCount == 3 ? 1 : 1 - sourceSide;
	}

	static bool canLoad(const QString &path, QString *error);
	bool loadSide(int side, const QString &path, QString *error);
	QString untitledCaption(int side) const;
	void startUntitled(int side);
	bool runDiff(QString *error, bool countOnly = false);
	void rebuildAlignment();
	void refreshSideMaps(int side);
	QStringList collectRealLines(int side, QList<bool> *ghostFlags = nullptr,
		QStringList *eols = nullptr) const;
	/** Each line keeps its own ending: in a file of mixed endings, and
	    in every file with Preserve original EOL on. */
	bool perLineEol(int side) const;
	/** The line ending a line is compared and saved with: its own where
	    lines keep theirs, the file's otherwise. */
	QString lineEol(int side, const QTextBlock &block) const;
	/** A line's own ending kept on its block's format, cleared when it
	    is the file's. */
	void setBlockEol(QTextBlockFormat &format, int side, const QString &eol) const;
	QString eolGlyph(int side, const QTextBlock &block) const;
	QString markerEol(int side, const QTextBlock &block) const;
	void updateEncodingLabels(int side);
	/** CMergeDoc::OpenDocs' question about files whose lines end
	    otherwise. */
	void suggestIgnoreEol();
	void computeWordSpans();
	void computeWordSpans(int blockIndex, const int first[3], const int last[3],
		const DIFFOPTIONS &options, int breakType, bool byteLevel);
	void applyHighlights();
	/** CMergeEditView::GetLineColors2: the background and the text color
	    of a row of a difference on a side, in the scheme's colors (the text
	    invalid for none); false for a row that keeps the plain text's. */
	bool diffLineColors(size_t blockIndex, int side, int row, QColor *background,
		QColor *text) const;
	void updateStatus();
	void updateDiffPane();
	void updatePaneStatus(int side);
	QString selectionStatus(int side) const;
	void applyTheme();
	void applyZoom(qreal pointSize);
	void applyDiffPaneTabStops();
	void updateHeader(int side);
	void updateHeaderStyles();
	void gotoDiff(int blockIndex, bool scroll = true);
	void setCurrentDiff(int blockIndex);
	int diffScrollLine(int blockIndex) const;
	void selectDiffAtViewLine(int viewLine);
	int nextActive(int from, int direction) const;
	int nextActiveFromLine(int viewLine, int direction) const;
	int activeDiffAtLine(int viewLine) const;
	int searchLine(int offset) const;
	void deselectDiffIfCursorNotInCurrentDiff(int side);
	void applyBlockCopy(int blockIndex, int sourceSide, int targetSide,
		bool joinUndo);
	bool applyAlignmentEdits(int side, const QStringList &oldLines,
		const QList<bool> &oldGhosts, const QList<bool> &rawFlags,
		const QStringList &newLines, const QList<bool> &newGhosts);
	void applyGhostFlags(int side, const QList<bool> &flags);
	void tagLastCommand(int side, bool alignment,
		const QList<bool> &flagsBefore, const QList<bool> &flagsAfter);
	void resetUndoHistory();
	void refreshAfterUndoRedo(const int countsBefore[3]);
	SaveResult saveSide(int side, QString *error);
	void setSideModified(int side, bool modified);
	/** CMergeEditView::OnEditOperation: an edit of the user's. */
	void userEdited(bool immediate);
	void paneScrolled(int pane);
	void gotoLine(int line, bool realLine, int pane, bool moveAnchor);
	void centerShownLine(int shownLine);
	void showLocationMenu(const QPoint &globalPos, int side, int line);
	void setMovedBlocks(bool detect);
	int viewLineOfShown(int shownLine) const;
	int shownLineOfView(int viewLine) const;
	int scrollRowOfView(int viewLine) const;
	int viewOfScrollRow(int row) const;
	int scrollRowsOfView(int viewLine) const;
	int scrollRowCount() const;
	int realLineOfView(int side, int viewLine) const;
	void syncScroll(int pane, int value);
	void syncHScroll(int pane, int value);
	/** Wrap Lines: the blank rows under the lines of each pane that keep
	    the panes aligned, worked out now or once the current event is
	    done (after an edit, which a rebuild of the alignment may follow). */
	void updateWrapPadding();
	void updateLocationBands();
	void scheduleWrapPadding();
	bool m_wrapLines = false;
	bool m_wrapPending = false;
	std::vector<int> m_rowBefore; // with Wrap Lines: the rows before each view line
	void hideLines();
	void applyHiddenLines();
	bool blockFiltered(int blockIndex) const;
	bool hasInvisibleLines(int firstDiff, int lastDiff) const;
	bool equalCurrentWordDiff(int pane, const QTextCursor &cursor) const;
	void rescanIfMerged();
	void updateLocationViewport();
	void ensureFilterBar();
	void hideFilterBar();
	void closeDisplayFilterBar();

	int m_paneCount = 2;
	bool m_readOnly[3] = {};
	DiffTextEdit *m_panes[3];
	// WinMerge's path bar over each pane, and what it was last given
	// (CMergeDoc::m_sCurrentHeaderTitle)
	FilepathEdit *m_headers[3] = {};
	QString m_headerTexts[3];
	std::function<bool()> m_savePrompt;
	QLabel *m_posLabels[3];
	QLabel *m_encLabels[3];
	QLabel *m_syntaxLabels[3];
	// CMergeDoc::m_bChangedSchemeManually, with the type chosen: a pane's
	// syntax type, or kAutoSyntax for the one its extension gives
	int m_syntaxManual[3] = { kAutoSyntax, kAutoSyntax, kAutoSyntax };
	QLabel *m_eolLabels[3];
	std::unique_ptr<SyntaxHighlighter> m_highlighters[3];
	LocationPane *m_locationPane;
	Side m_sides[3];
	QLabel *m_status;
	std::vector<Block> m_blocks;
	std::vector<WordSpan> m_wordSpans;
	QStringList m_realLines[3];      // side's real lines as of the last diff run
	QStringList m_realEols[3];       // and their line endings
	bool m_ignoreEol = false;        // Yes to the question, for this comparison
	QString m_fileExt;               // the language's extension, by the command line
	QString m_saveAsPath;            // where a side is saved, by the command line
	/** The path the highlighting goes by: the file's, or one with the
	    command line's extension. */
	QString highlightPath(const QString &path) const;
	/** SetTextTypesByFileType for a pane: its extension's type, another
	    pane's, or XML by a declaration on contentPane's first line. */
	LangServices::TextDefinition *autoSyntaxDefinition(int pane, int contentPane) const;
	/** A pane's highlighter again, by the type chosen or its own. */
	void rebuildHighlighter(int pane, int contentPane = 0);
	/** UpdateSyntaxStatus. */
	void updateSyntaxLabel(int pane);
	/** ShowSyntaxTypeMenu, from a click on the syntax column. */
	void showSyntaxTypeMenu(int pane, const QPoint &globalPos);
	QSet<int> m_movedLines[3];       // real lines inside moved blocks
	QHash<int, int> m_movedRight;    // the first file's moved lines -> the second's
	std::vector<int> m_realToView[3]; // real line -> view line, ditto
	QList<int> m_lineNumbers[3];      // view line -> 1-based real number, -1 ghost
	struct UndoRef
	{
		int side = 0;
		int viewLine = 0; // where the edit happened, to reselect after undo
		// alignment commands are the ghost-line edits of a recompare:
		// they replay silently around the user's own edits, like
		// WinMerge's rescan (whose ghost operations bypass undo)
		bool alignment = false;
		// a block-copy command: undoing it re-selects the difference,
		// like WinMerge's OnEditUndo (CE_ACTION_MERGE -> OnCurdiff);
		// undone typing selects nothing there
		bool merge = false;
		// ghost flags of the whole pane before/after a programmatic
		// command (alignment or merge); undo/redo restores them, since
		// Qt does not bring block user data back. Empty for user edits.
		QList<bool> flagsBefore;
		QList<bool> flagsAfter;
	};
	QList<UndoRef> m_undoOrder;       // chronological edit order across panes
	QList<UndoRef> m_redoOrder;
	// the display filter, the view lines it hides (as of the last
	// comparison; empty when it hides none) and, while some are hidden,
	// how many lines show before each view line
	std::unique_ptr<LineFilterHelper> m_displayFilter;
	QList<bool> m_hiddenLines;
	std::vector<int> m_shownBefore;
	DisplayFilterBar *m_filterBar = nullptr; // exists while it is shown
	QVBoxLayout *m_layout = nullptr;
	int m_diffCount = 0;
	int m_current = -1; // index into m_blocks; -1 = none
	CurrentWordDiff m_curWordDiff;
	int m_activePane = 0;
	bool m_syncing = false;
	bool m_diffStale = false;
	// the automatic rescan (OPT_AUTOMATIC_RESCAN): the wait after typing
	// (IDT_RESCAN) and when the differences were last worked out
	// (m_LastRescan)
	QTimer *m_rescanTimer = nullptr;
	QElapsedTimer m_lastRescan;
	int m_undoSteps[3] = {};
	int m_drawnWordSpans[3] = {};
	bool m_recordingAlignment = false;
	QAction *m_actSave = nullptr;
	QAction *m_actAutoMerge = nullptr;
	QAction *m_autoMergeSeparator = nullptr;
	/** CMergeDoc::m_bAutoMerged: merged once, until nothing is left to
	    undo or the files load again. */
	bool m_autoMerged = false;
	void updateAutoMergeAction();
	void autoMergedUndone();
	QAction *m_actCopyFromLeft = nullptr;
	QAction *m_actCopyFromRight = nullptr;
	QAction *m_actDiffPane = nullptr;
	QWidget *m_diffPaneWidget = nullptr;
	QPlainTextEdit *m_diffPaneEdits[3] = {};
	PaneSearch *m_search[3] = {};
};
