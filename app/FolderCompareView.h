// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <optional>
#include <vector>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QTemporaryDir>
#include <QWidget>
#include "FolderCompareDriver.h"
#include "PatchTool.h"
#include "FolderReportDialog.h"
#include "TempFile.h"

class DisplayFilterBar;
class QAction;
class QLabel;
class QMenu;
class QProgressBar;
class QPushButton;
class QTimer;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;

/**
 * Two-way folder comparison view: runs the engine comparison on a worker
 * thread with live progress and cancellation, then shows the recursive
 * result as a hierarchical tree (folders as expandable nodes) or a flat
 * list. It goes by the global file filter as it is when the comparison
 * starts (lm::cloneFileFilter), shown on its status bar, and supports
 * multi-selection copy between sides and delete-to-trash. A display
 * filter, typed in the filter bar or made from a column's header menu,
 * hides items of the result without comparing again.
 * Double-clicking a file that exists on both sides asks the main window
 * to open a file comparison.
 */
class FolderCompareView : public QWidget
{
	Q_OBJECT
public:
	explicit FolderCompareView(QWidget *parent = nullptr);
	~FolderCompareView() override;

	/** Start the comparison asynchronously. */
	void start(const QString &leftDir, const QString &rightDir);
	/** Same, for two or three folders (3-way folder compare). */
	void start(const QStringList &dirs);
	/** Whether the comparison takes the subfolders in (WinMerge's
	    "Include subfolders", CDiffContext::m_bRecursive), set before it
	    starts. Without them, the subfolders are items of their own, which
	    open in this window, and ".." goes up to the parent folders. */
	void setRecursive(bool recursive) { m_recursive = recursive; }
	bool isRecursive() const { return m_recursive; }
	/** The folders compared. */
	QStringList roots() const;

	/** A file opened from this comparison was saved: refresh its row,
	    WinMerge's CDirDoc::UpdateChangedItem. */
	void updateSavedItem(const QStringList &paths, int significantDiffs);

	/** Whether the background comparison is still running (for tests). */
	bool isComparingForTest() const { return isComparing(); }
	/** A comparison is running. */
	bool isComparing() const { return m_job != nullptr; }
	/** CDirDoc::SaveModified, as the window closes: a comparison still
	    running asks to close and stops on Yes, then a last comparison of
	    30 seconds or more asks too. false keeps the window open. */
	bool confirmClose();
	/** Whether closing may ask one of those questions. */
	bool asksOnClose() const;
	/** The last comparison's time, in milliseconds, as if it had taken
	    that long (for tests). */
	void setElapsedForTest(qint64 ms) { m_elapsedMs = ms; }
	/** Keep every comparison started from then on waiting before it
	    scans, until released or stopped (for tests). */
	static void holdComparisonsForTest(bool hold);
	/** Activate a row by file name, like a double click (for tests). */
	void activateRowForTest(const QString &name);
	/** The list itself, for keys sent to it, and the row with the
	    keyboard focus and whether it is expanded, by file name (for
	    tests). */
	QTreeWidget *treeForTest() const { return m_tree; }
	void setCurrentRowForTest(const QString &name);
	bool rowExpandedForTest(const QString &name) const;
	QTreeWidgetItem *rowForTest(const QString &name) const { return findRowByName(name); }
	/** The category role of a row by file name, -1 if absent (for
	    tests). */
	int rowCategoryForTest(const QString &name) const;
	/** The Result column text of a row by file name (for tests). */
	QString rowResultForTest(const QString &name) const;
	/** The icon in a row's Name column. */
	QIcon rowIconForTest(const QString &name) const;
	/** The comparison's result, and the list filled again from another
	    one (for tests). */
	const lm::FolderCompareResult &resultForTest() const { return m_result; }
	void populateForTest(const lm::FolderCompareResult &result) { populate(result); }
	/** The compare method shown on the status bar (for tests). */
	QString compareMethodTextForTest() const;
	/** The file filter this comparison ran with, as the status bar shows
	    it. */
	QString fileFilter() const { return m_fileFilter; }

	/** WinMerge's View menu filters (DirViewFilterSettings): which rows
	    the list shows. Each view keeps its own set, loaded from the saved
	    options; toggling one saves it and redisplays this view. */
	enum ShowFilter
	{
		ShowIdentical,
		ShowDifferent,
		ShowUniqueLeft,
		ShowUniqueMiddle,
		ShowUniqueRight,
		ShowSkipped,
		ShowBinaries,
		ShowDifferentLeftOnly,   ///< 3-way: only the left side differs
		ShowDifferentMiddleOnly,
		ShowDifferentRightOnly,
		ShowMissingLeftOnly,     ///< 3-way: missing on the left only
		ShowMissingMiddleOnly,
		ShowMissingRightOnly,
		ShowFilterCount
	};
	bool showFilter(ShowFilter filter) const { return m_show[filter]; }
	void setShowFilter(ShowFilter filter, bool on);

	/** CDirDoc::RefreshOptions, as Options closes with OK: the next
	    comparison of this window (a recompare, or a subfolder opened in
	    it) takes Options > Compare > Folder's "Include Subfolders" as it
	    is now; upstream's takes it at once, over the list shown. */
	void refreshOptions();
	/** View > Expand Subfolders (All, Different, Identical) and Collapse
	    All Subfolders: for the tree of a comparison with its subfolders
	    (OnUpdateViewExpandSubdirs). Expanding opens the folders of the
	    kind on top of the ones open (ExpandDifferentSubdirs...). */
	bool canExpandSubfolders() const;
	void expandAllSubfolders();
	void expandDifferentSubfolders();
	void expandIdenticalSubfolders();
	void collapseAllSubfolders();
	static bool savedShowFilter(ShowFilter filter);
	int sideCount() const { return m_sides; }
	/** Apply a filter without saving it (for tests). */
	void setShowFilterForTest(ShowFilter filter, bool on);
	/** Whether a row, by file name, is listed (for tests). */
	bool rowShownForTest(const QString &name) const;
	int hiddenRowsForTest() const { return m_hiddenRows; }

	// --- WinMerge's Tools > Generate Patch from the list ---

	/** CDirView::OnToolsGeneratePatch: the files of the selected items in
	    the patch dialog, the identical and skipped ones only if the user
	    wants them. */
	void generatePatch();
	/** Whether a selected item, or a file in a selected folder, is
	    identical, skipped or in error (DirActions::IsItemIdenticalOrSkipped). */
	bool selectionHasIdenticalOrSkipped() const;
	/** CreatePatchItems: the selected items' files, a folder's in it, as
	    pairs named by their paths in the compared folders; the ones with
	    differences only, or every one. */
	QList<lm::PatchFiles> patchItems(bool diffsOnly) const;

	// --- WinMerge's Tools > Generate Report (CDirView::OnToolsGenerateReport)

	/** The report dialog, then the report of the list as it shows; nothing
	    while a comparison runs. */
	void generateReport();
	/** The command line's -or: the report written as the comparison ends,
	    with the saved options and no dialog nor message. */
	void setReportFile(const QString &path) { m_reportFile = path; }
	/** What the report takes from the list: the folders compared as they
	    are shown, the visible columns in their order, the rows as listed. */
	lm::FolderReportData reportData(QList<QTreeWidgetItem *> *items = nullptr) const;
	/** Write the report as asked: its file, or a temporary one kept for
	    the clipboard; the clipboard; then, from the dialog, the message
	    and the report opened if asked. False after its error. */
	bool writeReport(const lm::ReportSettings &settings, bool fromCommandLine);
	/** "Include file compare report": each file that differs or that a
	    side misses gets its own report in "<report>.files", its row a link
	    to it. */
	void writeFileReports(const QString &path, const QList<QTreeWidgetItem *> &items,
		lm::FolderReportData *data);

	// --- WinMerge's hidden items (CDiffContext::m_vCurrentlyHiddenItems):
	// items the user took out of the list, kept out across recompares ---

	/** CDirView::OnHideFilenames: the selected items leave the list, and
	    their paths join the hidden ones. */
	void hideSelectedItems();
	/** CDirView::OnViewShowHiddenItems: every hidden item shows again. */
	void showHiddenItems();
	/** The hidden items, each by its path inside the compared folders
	    (DIFFITEM::getItemRelativePath), in the order they were hidden. */
	QStringList hiddenItems() const { return m_hiddenItems; }
	/** CDirDoc::SetHiddenItems: the items to keep out of the list, as a
	    project file lists them; set before the comparison starts. */
	void setHiddenItems(const QStringList &items);
	/** Copy one row between sides without the confirmation (for
	    tests). */
	/** What a selection of items compares (DirActions' SELECTIONTYPE): by
	    the sides the items are on, or the named side of each of two. */
	enum SelectionType
	{
		SelectionNormal,
		SelectionLeft1Left2,
		SelectionRight1Right2,
		SelectionLeft1Right2,
		SelectionLeft2Right1,
	};
	/** Select the rows of these names, and only them (for tests). */
	void selectRowsForTest(const QStringList &names);
	/** The selection's context menu, as a right click builds it (for
	    tests). */
	void buildContextMenuForTest(QMenu *menu) { buildContextMenu(menu); }
	void copyRowForTest(const QString &name, int sourceSide, int targetSide);
	/** Copy these rows' items of a side into a folder, without the
	    folder dialog and the confirmation (for tests). */
	void copyRowsToForTest(const QStringList &names, int sourceSide, const QString &destination);
	/** Pick the folder of Copy > Left to... and the others instead of the
	    folder dialog: called with the dialog's title and its start folder,
	    returns the folder, empty for Cancel (for tests; an empty function
	    puts the dialog back). */
	static void setDestinationChooserForTest(
		std::function<QString(const QString &title, const QString &start)> chooser);
	/** Delete one row's sides without the confirmation (for tests). */
	void deleteRowForTest(const QString &name, const QList<int> &sides);

	// --- WinMerge's display filter: the filter bar (CDirFilterBar) and
	// the filter itself (DirViewFilterSettings::displayFilterHelper), both
	// this window's own ---

	/** What Ctrl+Shift+L does (CDirView::OnViewDisplayFilterBar): show
	    the bar, the filter in use in its field, and put the keyboard
	    there. */
	void showDisplayFilterBar();
	/** What the View menu item does (CDirFrame::OnViewDisplayFilterBar):
	    show the bar, or close it. The filter stays in use either way. */
	void toggleDisplayFilterBar();
	bool displayFilterBarShown() const { return m_filterBar != nullptr; }
	/** The bar's Apply (CDirView::OnViewDisplayFilterBarApply): the
	    field's filter is the one the list is shown by from then on. */
	void applyDisplayFilter();
	/** CDirView::SetDisplayFileFilter: the command line's display filter
	    (-displayfilter, -fd), set before the comparison lists the items. */
	void setDisplayFileFilter(const QString &filter);
	/** CDirView::SyncDisplayFileFilterUI: the bar shown with that filter
	    in its field, applied when it reads; the bar's list keeps it out. */
	void syncDisplayFileFilterUI();
	/** The filter the list is shown by, empty when there is none. */
	QString displayFilter() const { return m_displayFilter.mask(); }
	DisplayFilterBar *displayFilterBarForTest() const { return m_filterBar; }
	/** A column's name in upstream's registry ("Name", "Path", "Status",
	    "Lsize", "Rmtime"...), which says what filters by it. */
	QString columnRegistryName(int column) const;
	/** The header menu of a column as a right click on it builds it;
	    false when the column has nothing to offer (for tests too). */
	bool buildHeaderMenu(QMenu *menu, int column);

	/** Keep extracted-archive temp trees alive for this view's
	    lifetime (WinMerge's CTempPathContext). */
	void adoptTempDirs(std::vector<std::unique_ptr<QTemporaryDir>> dirs)
	{
		m_tempDirs = std::move(dirs);
	}
	/** CTempPathContext's m_strRoot and m_strDisplayRoot: the folders an
	    archive comparison started in (an archive's extraction, a plain
	    folder as it is) and what they stand for (the archive's path). */
	void setArchiveRoots(const QStringList &roots, const QStringList &sources)
	{
		m_archiveRoots = roots;
		m_archiveSources = sources;
	}

public slots:
	void recompare();

signals:
	/** 2-way activation: either path empty when the item is on one side
	    only (opened as an untitled pane). */
	void openFileComparisonRequested(const QString &leftPath, const QString &rightPath);
	/** The file filter pane was clicked: open Tools > Filters. */
	void filtersRequested();
	/** 3-way activation: the three paths, empty for a side the item is
	    not on (opened as an untitled pane). */
	void openFileComparison3Requested(const QStringList &paths);
	/** A comparison ended (CDirView::Redisplay's SetLastCompareResult):
	    how many items differ, or -1 when it failed or was stopped. */
	void compared(int differences);
	/** Other folders are compared in this window now (a subfolder or the
	    parent folders of a comparison without the subfolders). */
	void rootsChanged();
	/** A comparison of these folders asked for in a window of its own
	    (Ctrl held as a folder item or ".." opens). */
	void openFolderComparisonRequested(const QStringList &dirs);

protected:
	/** Esc stops a running comparison, like CDirView; otherwise it goes
	    up to the window (Options > Close windows with 'Esc'). */
	void keyPressEvent(QKeyEvent *event) override;
	/** Enter in the list goes to enterPressed, on every platform (Qt's
	    list activates its item with it everywhere but on macOS). */
	bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
	void applyTheme();
	void itemActivated(QTreeWidgetItem *item, int column);
	void updateProgress();
	void compareFinished();
	void copySelected(int sourceSide, int targetSide);
	/** CDirView::OnCtxtDirCopyTo: the selected items of a side copied
	    into a folder picked for them. */
	void copySelectedTo(int sourceSide);
	void deleteSelected(const QList<int> &sides);

private:
	/** CDirView::OnChar: Enter on a folder of the tree expands or
	    collapses it, on any other item opens the selection. */
	void enterPressed();
	void populate(const lm::FolderCompareResult &result);
	void rebuildRows();
	void setupColumns();
	void applyListFont();
	QTreeWidgetItem *findRowByName(const QString &name) const;
	void updateStatusLine();
	QString sideName(int side) const;
	void copyRows(const QList<QTreeWidgetItem *> &rows, int sourceSide,
		int targetSide);
	void copyRowsTo(const QList<QTreeWidgetItem *> &rows, int sourceSide,
		const QString &destination);
	/** Upstream's SIDE_TYPE of a side: 0 left, 1 middle, 2 right. */
	int sideType(int side) const;
	void deleteRows(const QList<QTreeWidgetItem *> &rows,
		const QList<int> &sides);
	void adjustCategoryCounters(lm::FolderCompareItem::Category from,
		lm::FolderCompareItem::Category to);
	void buildContextMenu(QMenu *menu);
	/** The selected items, in the list's order (CDirView's selection). */
	QList<QTreeWidgetItem *> selectedResultRows() const;
	/** CDirView::AreItemsComparable: the selection compares as one. */
	bool itemsComparable(SelectionType type) const;
	/** CDirView::AreItemsComparableIndivisually: each selected item
	    compares by itself. */
	bool itemsComparableIndividually() const;
	/** CDirView::OpenSelection: one item compares its sides, two or
	    three compare with each other. */
	void openSelection(SelectionType type);
	/** CDirView::OnMergeCompare: the selection as one, or its items one
	    by one. */
	void compareSelection();
	/** One item's sides compared (CDirView::Open of one item). */
	void openRow(QTreeWidgetItem *row);
	/** A folder item's sides compared, in this window or one of its own
	    with Ctrl held; a side the folder is not on is offered to be
	    created first (CreateFoldersPair). */
	void openFolderRow(QTreeWidgetItem *row);
	/** CheckAllowUpwardDirectory: whether a comparison without its
	    subfolders has a ".." (Never: none), one that goes nowhere (No:
	    disabled, at an archive's root) or one up to the folders the
	    compared ones are in (Regular, those in parents). */
	enum class Upward { Never, No, Regular };
	Upward upwardDirectory(QStringList *parents) const;
	/** CDirView::OpenParentDirectory: the parent folders, in this window
	    or one of its own with Ctrl held. */
	void openParentFolders();
	/** Compare other folders in this window. */
	void compareInPlace(const QStringList &dirs);
	int colSize(int side) const { return 3 + side; }
	int colDate(int side) const { return 3 + m_sides + side; }
	int colCount() const { return 3 + 2 * m_sides; }
	void fillRow(QTreeWidgetItem *row, const lm::FolderCompareItem &item);
	void setRowCategory(QTreeWidgetItem *row,
		lm::FolderCompareItem::Category category,
		lm::FolderCompareItem::ThreeWayInfo threeWay, bool isDir);
	QTreeWidgetItem *folderNode(const QString &folder,
		QHash<QString, QTreeWidgetItem *> &nodes);
	void updateRowFromDisk(QTreeWidgetItem *row);
	void refreshRenameMoveRows();
	void compareWithRenamedMoved();
	void applyShowFilters();
	bool rowShowable(QTreeWidgetItem *row, bool treeMode,
		bool insideShown) const;
	/** A row's path inside the compared folders, as the hidden items
	    name it. */
	static QString rowRelativePath(const QTreeWidgetItem *row);
	const lm::FolderCompareItem *resultItem(const QTreeWidgetItem *row) const;
	lm::FolderCompareItem *resultItem(const QTreeWidgetItem *row);
	void ensureFilterBar();
	void hideFilterBar();
	void closeDisplayFilterBar();
	void updateActions();
	QString sidePath(QTreeWidgetItem *row, int side) const;
	QString intendedSidePath(QTreeWidgetItem *row, int side) const;

	QString m_roots[3];
	/** The folder Copy > Left to... last copied into (CDirView's
	    m_lastCopyFolder), where its dialog starts. */
	QString m_lastCopyFolder;
	int m_sides = 2;
	bool m_recursive = true;
	/** Options' "Include Subfolders" once Options closed with OK, for the
	    next comparison (refreshOptions). */
	std::optional<bool> m_nextRecursive;
	/** The tree's open folders, by their path inside the compared ones
	    (WinMerge's ViewCustomFlags::EXPANDED on their items). */
	QSet<QString> m_expandedFolders;
	/** A recompare opens the folders that were open (OnRefresh's
	    SaveTreeState); a new comparison as the options say. */
	bool m_keepTreeState = false;
	/** The folders are opened or closed by the code, not by the user. */
	bool m_applyingExpansion = false;
	enum class SubfolderKind { All, Different, Identical };
	void markExpandedFolders(SubfolderKind kind);
	void applyExpandedFolders();
	int m_rowsRemoved = 0; // rows dropped since the scan (delete ops)
	bool m_show[ShowFilterCount] = {};
	int m_hiddenRows = 0; // result items the View filters leave out
	QStringList m_hiddenItems; // hidden by the user, in the order hidden
	QSet<QString> m_hiddenSet; // the same, to look them up
	std::vector<std::unique_ptr<QTemporaryDir>> m_tempDirs;
	QStringList m_archiveRoots;
	QStringList m_archiveSources;
	/** The command line's report file (CDirDoc::m_sReportFile). */
	QString m_reportFile;
	/** The last report's temporary file, the clipboard's, kept till the
	    next report or this comparison's end (CDirDoc::m_tempFile). */
	std::unique_ptr<TempFile> m_reportTempFile;
	lm::FolderCompareResult m_result;
	lm::FolderDisplayFilter m_displayFilter;
	DisplayFilterBar *m_filterBar = nullptr; // exists while it is shown
	QVBoxLayout *m_layout;
	QTreeWidget *m_tree;
	QLabel *m_status;
	// WinMerge's file filter pane: the filter of the last run
	QToolButton *m_filterButton;
	QString m_fileFilter;
	// WinMerge's compare method pane: the method of the last run, a
	// click away from another one (saved, then recompared)
	QToolButton *m_methodButton;
	int m_compareMethod = 0;
	QProgressBar *m_progress;
	QPushButton *m_cancelButton;
	QTimer *m_progressTimer;
	QAction *m_actTreeMode;
	QAction *m_actCopyRight;
	QAction *m_actCopyLeft;
	QAction *m_actDeleteLeft;
	QAction *m_actDeleteRight;
	QAction *m_actDeleteBoth;
	std::shared_ptr<lm::FolderCompareJob> m_job;
	QFutureWatcher<lm::FolderCompareResult> m_watcher;
	/** From the comparison's start (CDirDoc::m_compareStart), and what
	    the last one took, stopped ones too (m_elapsed): a running one
	    leaves the previous time until it ends. */
	QElapsedTimer m_compareClock;
	qint64 m_elapsedMs = 0;
};
