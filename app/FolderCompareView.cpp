// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"

#include "FolderCompareView.h"
#include "DiffContext.h"
#include "DiffItem.h"
#include "OptionsDef.h"
#include "OptionsMgr.h"
#include "paths.h"
#include "DisplayFilterBar.h"
#include "EngineOptions.h"
#include "OptionsFont.h"
#include "FileFilterHelper.h"
#include "FileFilterMenu.h"
#include "FileFilters.h"
#include "ArchiveCompare.h"
#include "FileOps.h"
#include "FileReport.h"
#include "Icons.h"
#include "MessageBoxes.h"
#include "SandboxAccess.h"
#include "Theme.h"
#include "SyntaxColors.h"
#include <windows.h> // ports: COLOR_*

#include <QAction>
#include <QActionGroup>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QDesktopServices>
#include <QHeaderView>
#include <QUrl>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include "Dialogs.h"
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStyle>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>
#include <atomic>
#include <functional>
#include <iterator>

namespace
{

std::function<QString(const QString &, const QString &)> &destinationChooser()
{
	static std::function<QString(const QString &, const QString &)> chooser;
	return chooser;
}

/** FormatMenuItemString and FormatMenuItemStringTo's texts: the first when
    every selected item is counted, the second when some are not; by
    upstream's SIDE_TYPE of the source, then of the target (3 for "to..."). */
struct CopyItemText
{
	int source;
	int target;
	const char *all;
	const char *some;
	const char *name;
};
const CopyItemText kCopyItems[] = {
	{ 0, 1, QT_TRANSLATE_NOOP("FolderCompareView", "Left to Middle (%1)"),
		QT_TRANSLATE_NOOP("FolderCompareView", "Left to Middle (%1 of %2)"), "copyLeftToMiddle" },
	{ 0, 2, QT_TRANSLATE_NOOP("FolderCompareView", "Left to Right (%1)"),
		QT_TRANSLATE_NOOP("FolderCompareView", "Left to Right (%1 of %2)"), "copyLeftToRight" },
	{ 0, 3, QT_TRANSLATE_NOOP("FolderCompareView", "Left to... (%1)"),
		QT_TRANSLATE_NOOP("FolderCompareView", "Left to... (%1 of %2)"), "copyLeftTo" },
	{ 1, 0, QT_TRANSLATE_NOOP("FolderCompareView", "Middle to Left (%1)"),
		QT_TRANSLATE_NOOP("FolderCompareView", "Middle to Left (%1 of %2)"), "copyMiddleToLeft" },
	{ 1, 2, QT_TRANSLATE_NOOP("FolderCompareView", "Middle to Right (%1)"),
		QT_TRANSLATE_NOOP("FolderCompareView", "Middle to Right (%1 of %2)"), "copyMiddleToRight" },
	{ 1, 3, QT_TRANSLATE_NOOP("FolderCompareView", "Middle to... (%1)"),
		QT_TRANSLATE_NOOP("FolderCompareView", "Middle to... (%1 of %2)"), "copyMiddleTo" },
	{ 2, 1, QT_TRANSLATE_NOOP("FolderCompareView", "Right to Middle (%1)"),
		QT_TRANSLATE_NOOP("FolderCompareView", "Right to Middle (%1 of %2)"), "copyRightToMiddle" },
	{ 2, 0, QT_TRANSLATE_NOOP("FolderCompareView", "Right to Left (%1)"),
		QT_TRANSLATE_NOOP("FolderCompareView", "Right to Left (%1 of %2)"), "copyRightToLeft" },
	{ 2, 3, QT_TRANSLATE_NOOP("FolderCompareView", "Right to... (%1)"),
		QT_TRANSLATE_NOOP("FolderCompareView", "Right to... (%1 of %2)"), "copyRightTo" },
};

enum Column
{
	ColName = 0,
	ColFolder,
	ColResult,
	// per-side size and date columns follow, laid out by colSize()/colDate()
};

enum ItemRole
{
	RoleLeftPath = Qt::UserRole,
	RoleRightPath,
	RoleIsFile,
	RoleFolder,
	RoleName,
	RoleMiddlePath, ///< 3-way only
	RoleCategory,   ///< lm::FolderCompareItem::Category as int
	RoleFileType,   ///< lm::FolderCompareItem::FileType as int; kept
	                ///  across row updates, like WinMerge's type flags
	RoleThreeWay,   ///< lm::FolderCompareItem::ThreeWayInfo as int
	RoleItemIndex,  ///< the item's place in the result's list, where its
	                ///  folder and the engine's own item are
	RoleParentFolder, ///< the ".." row of a comparison without subfolders
	RoleImage,      ///< the lm::DiffImage the row shows, for the report
	RoleExprDiff,   ///< different by the additional comparison conditions;
	                ///  kept across row updates, like the engine's flag
	RoleRenameMoveGroup, ///< the set of renamed or moved items the row is
	                ///  in, -1 for none: the Result column sorts by it
};

/** A row of the list. The ".." row (CDirView's special item) heads it
    whatever it is sorted by. */
class FolderRow : public QTreeWidgetItem
{
public:
	using QTreeWidgetItem::QTreeWidgetItem;

	bool operator<(const QTreeWidgetItem &other) const override
	{
		const bool parent = data(0, RoleParentFolder).toBool();
		if (parent != other.data(0, RoleParentFolder).toBool())
		{
			const QTreeWidget *tree = treeWidget();
			const bool ascending = tree == nullptr
				|| tree->header()->sortIndicatorOrder() == Qt::AscendingOrder;
			return parent == ascending;
		}
		// ColStatusSort: by the set of renamed or moved items first, the
		// items in none ahead
		const QTreeWidget *tree = treeWidget();
		if (tree != nullptr && tree->sortColumn() == ColResult)
		{
			const auto group = [](const QTreeWidgetItem &row) {
				const QVariant value = row.data(0, RoleRenameMoveGroup);
				return value.isValid() ? value.toInt() : -1;
			};
			if (group(*this) != group(other))
				return group(*this) < group(other);
		}
		return QTreeWidgetItem::operator<(other);
	}
};


/** Saved keys and defaults of the View menu filters: WinMerge's OPT_SHOW_*
    (OptionsDef.h, OptionsInit.cpp), in ShowFilter order. */
const struct
{
	const char *key;
	bool fallback;
} kShowFilterOptions[] = {
	{ "Settings/ShowIdentical", true },
	{ "Settings/ShowDifferent", true },
	{ "Settings/ShowUniqueLeft", true },
	{ "Settings/ShowUniqueMiddle", true },
	{ "Settings/ShowUniqueRight", true },
	{ "Settings/ShowSkipped", false },
	{ "Settings/ShowBinaries", true },
	{ "Settings/ShowDifferentLeftOnly", true },
	{ "Settings/ShowDifferentMiddleOnly", true },
	{ "Settings/ShowDifferentRightOnly", true },
	{ "Settings/ShowMissingLeftOnly", true },
	{ "Settings/ShowMissingMiddleOnly", true },
	{ "Settings/ShowMissingRightOnly", true },
};
static_assert(std::size(kShowFilterOptions) == FolderCompareView::ShowFilterCount,
	"one saved option per View filter");
const QString kTreeSettingsKey = QStringLiteral("FolderCompare/TreeView");

/** Result column text. Like WinMerge's ColStatusGet, identical and
    different files are named by what the content compare took them for;
    the date, size and existence methods leave the type unknown. */
QString categoryText(lm::FolderCompareItem::Category category,
	lm::FolderCompareItem::FileType type, bool isDir,
	const QString &expression = QString())
{
	switch (category)
	{
	case lm::FolderCompareItem::Identical:
		switch (type)
		{
		case lm::FolderCompareItem::TextFiles:
			return QObject::tr("Text files are identical");
		case lm::FolderCompareItem::BinaryFiles:
			return QObject::tr("Binary files are identical");
		case lm::FolderCompareItem::ImageFiles:
			return QObject::tr("Image files are identical");
		case lm::FolderCompareItem::UnknownType:
			break;
		}
		return QObject::tr("Identical");
	case lm::FolderCompareItem::Different:
		// (the conditions that made the item different come first)
		if (!expression.isEmpty())
			return QObject::tr("Files are different (expr: %1)").arg(expression);
		switch (type)
		{
		case lm::FolderCompareItem::TextFiles:
			return QObject::tr("Text files are different");
		case lm::FolderCompareItem::BinaryFiles:
			return QObject::tr("Binary files are different");
		case lm::FolderCompareItem::ImageFiles:
			return QObject::tr("Image files are different");
		case lm::FolderCompareItem::UnknownType:
			break;
		}
		return isDir ? QObject::tr("Different")
			: QObject::tr("Files are different");
	case lm::FolderCompareItem::LeftOnly: return QObject::tr("Left only");
	case lm::FolderCompareItem::MiddleOnly: return QObject::tr("Middle only");
	case lm::FolderCompareItem::RightOnly: return QObject::tr("Right only");
	case lm::FolderCompareItem::MissingLeft:
		return QObject::tr("Does not exist on the left");
	case lm::FolderCompareItem::MissingMiddle:
		return QObject::tr("Does not exist in the middle");
	case lm::FolderCompareItem::MissingRight:
		return QObject::tr("Does not exist on the right");
	case lm::FolderCompareItem::Skipped: return QObject::tr("Skipped");
	case lm::FolderCompareItem::Error: return QObject::tr("Error");
	case lm::FolderCompareItem::Aborted: return QObject::tr("Item aborted");
	case lm::FolderCompareItem::NotCompared: return QString();
	}
	return {};
}

/** GetColImage: WinMerge's image of an item, by its result and, for
    files a content compare took, their kind. */
lm::DiffImage categoryImage(lm::FolderCompareItem::Category category,
	lm::FolderCompareItem::FileType type, bool isDir)
{
	using Item = lm::FolderCompareItem;
	using D = lm::DiffImage;
	const auto image = [isDir](D dir, D file) { return isDir ? dir : file; };
	switch (category)
	{
	case Item::Error: return D::Error;
	case Item::Aborted: return D::Abort;
	case Item::Skipped: return image(D::DirSkip, D::Skip);
	case Item::LeftOnly: return image(D::LDirUnique, D::LUnique);
	case Item::MiddleOnly: return image(D::MDirUnique, D::MUnique);
	// the second of two sides is the right one
	case Item::RightOnly: return image(D::RDirUnique, D::RUnique);
	case Item::MissingLeft: return image(D::LDirMissing, D::LMissing);
	case Item::MissingMiddle: return image(D::MDirMissing, D::MMissing);
	case Item::MissingRight: return image(D::RDirMissing, D::RMissing);
	case Item::Identical:
		switch (type)
		{
		case Item::TextFiles: return image(D::DirSame, D::TextSame);
		case Item::BinaryFiles: return image(D::DirSame, D::BinSame);
		case Item::ImageFiles: return image(D::DirSame, D::ImageSame);
		case Item::UnknownType: break;
		}
		return image(D::DirSame, D::Same);
	case Item::Different:
		switch (type)
		{
		case Item::TextFiles: return image(D::DirDiff, D::TextDiff);
		case Item::BinaryFiles: return image(D::DirDiff, D::BinDiff);
		case Item::ImageFiles: return image(D::DirDiff, D::ImageDiff);
		case Item::UnknownType: break;
		}
		return image(D::DirDiff, D::Diff);
	case Item::NotCompared: break;
	}
	// DIFFIMG_DIR, DIFFIMG_FILE: no result
	return image(D::Dir, D::File);
}

QIcon categoryIcon(lm::FolderCompareItem::Category category,
	lm::FolderCompareItem::FileType type, bool isDir)
{
	return lm::diffImage(categoryImage(category, type, isDir));
}

/** WinMerge's COMPAREFLAGS3WAY suffix on the Result column. */
QString threeWayText(lm::FolderCompareItem::ThreeWayInfo info)
{
	switch (info)
	{
	case lm::FolderCompareItem::MiddleRightIdentical:
		return QObject::tr(" (middle and right are identical)");
	case lm::FolderCompareItem::LeftRightIdentical:
		return QObject::tr(" (left and right are identical)");
	case lm::FolderCompareItem::LeftMiddleIdentical:
		return QObject::tr(" (left and middle are identical)");
	case lm::FolderCompareItem::NoInfo:
		break;
	}
	return {};
}

/** CDirView::GetColors: an item's background and text in the color
    scheme's folder colors (DIRCOLORSETTINGS): a filtered one's, one that
    is not in every folder's, a different one's, an identical one's, and
    the editor's text colors for the rest (an error, an item no longer
    compared). */
void itemColors(lm::FolderCompareItem::Category category, QColor *background, QColor *text)
{
	const lm::DirColors &colors = lm::dirColors();
	switch (category)
	{
	case lm::FolderCompareItem::Skipped:
		*background = colors.filtered;
		*text = colors.filteredText;
		return;
	case lm::FolderCompareItem::LeftOnly:
	case lm::FolderCompareItem::MiddleOnly:
	case lm::FolderCompareItem::RightOnly:
	case lm::FolderCompareItem::MissingLeft:
	case lm::FolderCompareItem::MissingMiddle:
	case lm::FolderCompareItem::MissingRight:
		*background = colors.notExistAll;
		*text = colors.notExistAllText;
		return;
	case lm::FolderCompareItem::Different:
		*background = colors.diff;
		*text = colors.diffText;
		return;
	case lm::FolderCompareItem::Identical:
		*background = colors.equal;
		*text = colors.equalText;
		return;
	default:
		*background = lm::syntaxColor(COLORINDEX_BKGND);
		*text = lm::syntaxColor(COLORINDEX_NORMALTEXT);
		return;
	}
}

QString sizeText(qint64 size)
{
	return size < 0 ? QString() : QLocale().toString(size);
}

QString dateText(const QDateTime &dt)
{
	return dt.isValid() ? QLocale().toString(dt, QLocale::ShortFormat) : QString();
}

/** COMPARISON_TIME_THRESHOLD_SECONDS: from then on a comparison took a
    long time, and closing its window asks first. */
constexpr qint64 kLongComparisonMs = 30 * 1000;

std::atomic<bool> &comparisonsHeld()
{
	static std::atomic<bool> held{ false };
	return held;
}

} // namespace

void FolderCompareView::setRowCategory(QTreeWidgetItem *row,
	lm::FolderCompareItem::Category category,
	lm::FolderCompareItem::ThreeWayInfo threeWay, bool isDir)
{
	const auto type = static_cast<lm::FolderCompareItem::FileType>(
		row->data(0, RoleFileType).toInt());
	const QString expression = row->data(0, RoleExprDiff).toBool()
		? m_result.additionalCondition : QString();
	QString text = categoryText(category, type, isDir, expression)
		+ threeWayText(threeWay);
	// ColStatusGet: after an error, an abort or a skip, an item the rename
	// and move detection matched says so, with the item of each side; one
	// a move was merged into says that its paths differ
	const lm::FolderCompareItem *item = resultItem(row);
	int group = -1;
	if (item != nullptr)
	{
		group = lm::renameMoveGroup(*item);
		if (group != -1 && category != lm::FolderCompareItem::Error
			&& category != lm::FolderCompareItem::Aborted
			&& category != lm::FolderCompareItem::Skipped)
			text = lm::renamedMovedText(m_result, *item);
		if (lm::itemPathsDiffer(*item))
			text += tr(" (paths differ)");
	}
	row->setData(0, RoleRenameMoveGroup, group);
	// (nothing for a folder with no result, as a comparison without the
	// subfolders leaves them)
	row->setText(ColResult, isDir && !text.isEmpty()
		? QObject::tr("Folder: %1").arg(text) : text);
	row->setData(0, RoleCategory, static_cast<int>(category));
	row->setData(0, RoleThreeWay, static_cast<int>(threeWay));
	row->setIcon(ColName, categoryIcon(category, type, isDir));
	row->setData(0, RoleImage, static_cast<int>(categoryImage(category, type, isDir)));
	// OnCustomDraw: the items in the scheme's colors, unless the folder
	// comparison colors none (OPT_DIRCLR_USE_COLORS)
	QColor color;
	QColor textColor;
	if (lm::dirColors().use)
		itemColors(category, &color, &textColor);
	for (int col = 0; col < colCount(); ++col)
	{
		row->setBackground(col, color.isValid() ? QBrush(color) : QBrush());
		row->setForeground(col, textColor.isValid() ? QBrush(textColor) : QBrush());
	}
}

void FolderCompareView::fillRow(QTreeWidgetItem *row,
	const lm::FolderCompareItem &item)
{
	row->setText(ColName, lm::itemNameText(m_result, item));
	row->setText(ColFolder, lm::itemFolderText(m_result, item));
	for (int i = 0; i < m_sides; ++i)
	{
		row->setText(colSize(i), sizeText(item.size[i]));
		row->setText(colDate(i), dateText(item.mtime[i]));
		row->setTextAlignment(colSize(i), Qt::AlignRight | Qt::AlignVCenter);
	}
	row->setData(0, RoleFileType, static_cast<int>(item.fileType));
	row->setData(0, RoleExprDiff, item.exprDiff);
	setRowCategory(row, item.category, item.threeWay, item.isDir);
	row->setData(0, RoleLeftPath, item.path[0]);
	if (m_sides == 3)
	{
		row->setData(0, RoleMiddlePath, item.path[1]);
		row->setData(0, RoleRightPath, item.path[2]);
	}
	else
		row->setData(0, RoleRightPath, item.path[1]);
	row->setData(0, RoleIsFile, !item.isDir);
	row->setData(0, RoleFolder, item.folder);
	row->setData(0, RoleName, item.name);
}

FolderCompareView::FolderCompareView(QWidget *parent)
	: QWidget(parent)
{
	for (int filter = 0; filter < ShowFilterCount; ++filter)
		m_show[filter] = savedShowFilter(static_cast<ShowFilter>(filter));

	auto *layout = new QVBoxLayout(this);
	m_layout = layout;
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	auto *toolbar = new QToolBar(this);
	toolbar->setIconSize(QSize(16, 16));
	toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
	// F5 arrives via the main window's Merge menu
	QAction *applyAction = toolbar->addAction(lm::icon(lm::Icon::Refresh), tr("Recompare"));
	applyAction->setToolTip(tr("Recompare (F5)"));
	connect(applyAction, &QAction::triggered, this, &FolderCompareView::recompare);
	toolbar->addSeparator();
	m_actTreeMode = toolbar->addAction(lm::icon(lm::Icon::TreeView), tr("Tree View"));
	m_actTreeMode->setCheckable(true);
	m_actTreeMode->setToolTip(tr("Tree View"));
	m_actTreeMode->setChecked(QSettings().value(kTreeSettingsKey, true).toBool());
	connect(m_actTreeMode, &QAction::toggled, this, [this](bool on) {
		QSettings().setValue(kTreeSettingsKey, on);
		rebuildRows();
	});
	toolbar->addSeparator();
	m_actCopyRight = toolbar->addAction(lm::icon(lm::Icon::CopyRight), tr("Copy to Right"));
	m_actCopyRight->setToolTip(tr("Copy to Right"));
	connect(m_actCopyRight, &QAction::triggered, this, [this]() { copySelected(0, 1); });
	m_actCopyLeft = toolbar->addAction(lm::icon(lm::Icon::CopyLeft), tr("Copy to Left"));
	m_actCopyLeft->setToolTip(tr("Copy to Left"));
	connect(m_actCopyLeft, &QAction::triggered, this, [this]() { copySelected(1, 0); });
	toolbar->addSeparator();
	m_actDeleteLeft = toolbar->addAction(lm::icon(lm::Icon::DeleteLeft), tr("Delete Left"));
	m_actDeleteLeft->setToolTip(tr("Delete Left"));
	connect(m_actDeleteLeft, &QAction::triggered, this, [this]() { deleteSelected({ 0 }); });
	m_actDeleteRight = toolbar->addAction(lm::icon(lm::Icon::DeleteRight), tr("Delete Right"));
	m_actDeleteRight->setToolTip(tr("Delete Right"));
	connect(m_actDeleteRight, &QAction::triggered, this, [this]() { deleteSelected({ 1 }); });
	m_actDeleteBoth = toolbar->addAction(lm::icon(lm::Icon::DeleteBoth), tr("Delete Both"));
	m_actDeleteBoth->setToolTip(tr("Delete Both"));
	connect(m_actDeleteBoth, &QAction::triggered, this, [this]() { deleteSelected({ 0, 1 }); });
	// tag with the lm::Icon so applyToolbarTheme() can re-render them
	applyAction->setData(static_cast<int>(lm::Icon::Refresh));
	m_actTreeMode->setData(static_cast<int>(lm::Icon::TreeView));
	m_actCopyRight->setData(static_cast<int>(lm::Icon::CopyRight));
	m_actCopyLeft->setData(static_cast<int>(lm::Icon::CopyLeft));
	m_actDeleteLeft->setData(static_cast<int>(lm::Icon::DeleteLeft));
	m_actDeleteRight->setData(static_cast<int>(lm::Icon::DeleteRight));
	m_actDeleteBoth->setData(static_cast<int>(lm::Icon::DeleteBoth));
	layout->addWidget(toolbar);

	m_tree = new QTreeWidget(this);
	setupColumns();
	m_tree->setRootIsDecorated(false);
	m_tree->setAlternatingRowColors(true);
	m_tree->setSortingEnabled(true);
	m_tree->setUniformRowHeights(true);
	m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
	m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
	// the font picked with View > Select Font, else the list's own
	// (CDirView::OnInitialUpdate), and another one picked (UpdateFont)
	applyListFont();
	connect(lm::FontWatch::instance(), &lm::FontWatch::changed, this,
		[this](lm::FontType type) {
			if (type == lm::FontType::Folder)
				applyListFont();
		});
	connect(m_tree, &QTreeWidget::itemActivated, this, &FolderCompareView::itemActivated);
	// the folders the user opens and closes stay so as the list is shown
	// again (the EXPANDED flag of WinMerge's items)
	const auto folderToggled = [this](QTreeWidgetItem *row, bool expanded) {
		if (m_applyingExpansion || row->data(0, RoleParentFolder).toBool())
			return;
		const QString folder = row->data(0, RoleFolder).toString();
		const QString name = row->data(0, RoleName).toString();
		const QString path = folder.isEmpty() ? name : folder + QLatin1Char('/') + name;
		if (expanded)
			m_expandedFolders.insert(path);
		else
			m_expandedFolders.remove(path);
	};
	connect(m_tree, &QTreeWidget::itemExpanded, this,
		[folderToggled](QTreeWidgetItem *row) { folderToggled(row, true); });
	connect(m_tree, &QTreeWidget::itemCollapsed, this,
		[folderToggled](QTreeWidgetItem *row) { folderToggled(row, false); });
	m_tree->installEventFilter(this);
	connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &FolderCompareView::updateActions);
	connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
		QMenu menu(this);
		buildContextMenu(&menu);
		menu.exec(m_tree->viewport()->mapToGlobal(pos));
	});
	// a right click on a column's header: what filters by that column
	// (CDirView::HeaderContextMenu)
	m_tree->header()->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(m_tree->header(), &QHeaderView::customContextMenuRequested, this,
		[this](const QPoint &pos) {
			const int column = m_tree->header()->logicalIndexAt(pos);
			QMenu menu(this);
			if (column >= 0 && buildHeaderMenu(&menu, column))
				menu.exec(m_tree->header()->viewport()->mapToGlobal(pos));
		});
	layout->addWidget(m_tree, 1);

	auto *statusRow = new QHBoxLayout;
	statusRow->setContentsMargins(6, 3, 6, 3);
	m_status = new QLabel(this);
	statusRow->addWidget(m_status, 1);
	// WinMerge's file filter status pane: the filter this comparison ran
	// with, a click away from Tools > Filters (DirView::OnStatusBarClick)
	m_filterButton = new QToolButton(this);
	m_filterButton->setObjectName(QStringLiteral("fileFilterPane"));
	m_filterButton->setMinimumWidth(140);
	m_filterButton->setMaximumWidth(260);
	connect(m_filterButton, &QToolButton::clicked, this,
		&FolderCompareView::filtersRequested);
	statusRow->addWidget(m_filterButton);
	// WinMerge's compare method status pane (DirView::OnStatusBarClick):
	// picking a method saves it and rescans this comparison
	m_methodButton = new QToolButton(this);
	m_methodButton->setToolTip(tr("Compare method"));
	m_methodButton->setPopupMode(QToolButton::InstantPopup);
	auto *methodMenu = new QMenu(m_methodButton);
	auto *methodGroup = new QActionGroup(methodMenu);
	for (int method = 0; method < lm::kCompareMethodCount; ++method)
	{
		QAction *action = methodMenu->addAction(lm::compareMethodName(method));
		action->setCheckable(true);
		action->setData(method);
		methodGroup->addAction(action);
		connect(action, &QAction::triggered, this, [this, method]() {
			lm::saveCompareMethod(method);
			recompare();
		});
	}
	// the radio follows the saved option, as upstream's does
	connect(methodMenu, &QMenu::aboutToShow, this, [methodMenu]() {
		const int saved = lm::currentCompareMethod();
		for (QAction *action : methodMenu->actions())
			action->setChecked(action->data().toInt() == saved);
	});
	m_methodButton->setMenu(methodMenu);
	m_compareMethod = lm::currentCompareMethod();
	m_methodButton->setText(lm::compareMethodName(m_compareMethod));
	statusRow->addWidget(m_methodButton);
	m_progress = new QProgressBar(this);
	m_progress->setMaximumWidth(240);
	m_progress->setVisible(false);
	statusRow->addWidget(m_progress);
	m_cancelButton = new QPushButton(tr("Cancel"), this);
	m_cancelButton->setVisible(false);
	connect(m_cancelButton, &QPushButton::clicked, this, [this]() {
		if (m_job)
			m_job->requestAbort();
		m_cancelButton->setEnabled(false);
		m_status->setText(tr("Cancelling\xE2\x80\xA6"));
	});
	statusRow->addWidget(m_cancelButton);
	layout->addLayout(statusRow);

	m_progressTimer = new QTimer(this);
	m_progressTimer->setInterval(150);
	connect(m_progressTimer, &QTimer::timeout, this, &FolderCompareView::updateProgress);
	connect(&m_watcher, &QFutureWatcher<lm::FolderCompareResult>::finished,
		this, &FolderCompareView::compareFinished);

	updateActions();
	// last: every widget this touches must already exist
	applyTheme();
	connect(lm::Theme::instance(), &lm::Theme::changed,
		this, &FolderCompareView::applyTheme);
}

/** Follow the application theme like the file compare does: the tree,
 *  filter field and status bar get explicit palettes (the platform
 *  palette may disagree with the chosen theme), and the rows are
 *  rebuilt so the category colors switch set. */
void FolderCompareView::applyTheme()
{
	const bool dark = lm::Theme::instance()->dark();
	QPalette pal;
	if (dark)
	{
		pal.setColor(QPalette::Base, QColor(0x1e, 0x1e, 0x1e));
		pal.setColor(QPalette::AlternateBase, QColor(0x24, 0x24, 0x24));
		pal.setColor(QPalette::Text, QColor(0xd4, 0xd4, 0xd4));
		pal.setColor(QPalette::Window, QColor(0x2a, 0x2a, 0x2a));
		pal.setColor(QPalette::WindowText, QColor(0xd4, 0xd4, 0xd4));
		pal.setColor(QPalette::PlaceholderText, QColor(0x70, 0x70, 0x70));
		pal.setColor(QPalette::Highlight, QColor(0x26, 0x4f, 0x78));
		pal.setColor(QPalette::HighlightedText, QColor(0xe6, 0xe6, 0xe6));
		pal.setColor(QPalette::Button, QColor(0x2a, 0x2a, 0x2a));
		pal.setColor(QPalette::ButtonText, QColor(0xd4, 0xd4, 0xd4));
	}
	else
	{
		pal.setColor(QPalette::Base, Qt::white);
		pal.setColor(QPalette::AlternateBase, QColor(0xf6, 0xf6, 0xf6));
		pal.setColor(QPalette::Text, Qt::black);
		pal.setColor(QPalette::Window, QColor(0xf0, 0xf0, 0xf0));
		pal.setColor(QPalette::WindowText, QColor(0x10, 0x10, 0x10));
		pal.setColor(QPalette::PlaceholderText, QColor(0x88, 0x88, 0x88));
		pal.setColor(QPalette::Highlight, QColor(0xb5, 0xd5, 0xff));
		pal.setColor(QPalette::HighlightedText, Qt::black);
		pal.setColor(QPalette::Button, QColor(0xf0, 0xf0, 0xf0));
		pal.setColor(QPalette::ButtonText, QColor(0x10, 0x10, 0x10));
	}
	setPalette(pal);
	setAutoFillBackground(true); // gaps between widgets follow the theme
	// the list on the scheme's margin color, or the system's window
	// (CDirView::RefreshOptions), its text the system's
	QPalette listPalette = pal;
	const QColor margin = lm::dirColors().use ? lm::dirColors().margin
		: lm::systemColor(COLOR_WINDOW);
	listPalette.setColor(QPalette::Base, margin);
	listPalette.setColor(QPalette::AlternateBase,
		margin.lightness() < 128 ? margin.lighter(112) : margin.darker(104));
	listPalette.setColor(QPalette::Text, lm::systemColor(COLOR_WINDOWTEXT));
	m_tree->setPalette(listPalette);
	m_status->setStyleSheet(dark
		? QStringLiteral("QLabel { background: #2c2c2c; color: #b8b8b8; }")
		: QStringLiteral("QLabel { background: #ececec; color: #303030; }"));
	// room on the right for the menu arrow, which otherwise sits on the text
	const QString methodArrow = QStringLiteral(
		" QToolButton::menu-indicator { subcontrol-origin: padding;"
		" subcontrol-position: right center; right: 5px; }");
	m_methodButton->setStyleSheet((dark
		? QStringLiteral("QToolButton { background: #2c2c2c; color: #b8b8b8;"
			" border: 1px solid #4a4a4a; border-radius: 3px;"
			" padding: 1px 20px 1px 6px; }"
			" QToolButton:hover { background: #3a3a3a; }")
		: QStringLiteral("QToolButton { background: #ececec; color: #303030;"
			" border: 1px solid #c4c4c4; border-radius: 3px;"
			" padding: 1px 20px 1px 6px; }"
			" QToolButton:hover { background: #dedede; }")) + methodArrow);
	m_filterButton->setStyleSheet(dark
		? QStringLiteral("QToolButton { background: #2c2c2c; color: #b8b8b8;"
			" border: 1px solid #4a4a4a; border-radius: 3px; padding: 1px 6px; }"
			" QToolButton:hover { background: #3a3a3a; }")
		: QStringLiteral("QToolButton { background: #ececec; color: #303030;"
			" border: 1px solid #c4c4c4; border-radius: 3px; padding: 1px 6px; }"
			" QToolButton:hover { background: #dedede; }"));
	// header row of the tree follows the view palette on all platforms
	m_tree->header()->setPalette(pal);
	lm::applyToolbarTheme(this);
	rebuildRows();
}

bool FolderCompareView::confirmClose()
{
	// no closing while the comparison runs, unless the answer is Yes: it
	// stops then, and the window waits for it
	if (isComparing())
	{
		if (!lm::askCloseComparingWindow(this))
			return false;
		m_job->requestAbort();
		m_watcher.waitForFinished();
		// the stopped comparison's time, as its end sets it; the results
		// come when the window stays
		m_elapsedMs = m_compareClock.elapsed();
	}
	if (m_elapsedMs >= kLongComparisonMs && !lm::askCloseLongComparisonWindow(this))
		return false;
	return true;
}

bool FolderCompareView::asksOnClose() const
{
	return isComparing() || m_elapsedMs >= kLongComparisonMs;
}

void FolderCompareView::holdComparisonsForTest(bool hold)
{
	comparisonsHeld().store(hold);
}

FolderCompareView::~FolderCompareView()
{
	if (m_job)
		m_job->requestAbort();
	m_watcher.waitForFinished();
}

/** The folder comparison's font (OPT_FONT_DIRCMP) on the list and its
    header, the one picked or, for none, the list's own. */
void FolderCompareView::applyListFont()
{
	m_tree->setFont(lm::customFont(lm::FontType::Folder) ? lm::font(lm::FontType::Folder) : QFont());
}

/** Header labels for the current side count: 2-way keeps the classic
    left/right pairs, 3-way inserts the middle columns. */
void FolderCompareView::setupColumns()
{
	QStringList labels{ tr("Name"), tr("Folder"), tr("Comparison result") };
	if (m_sides == 3)
		labels << tr("Left size") << tr("Middle size") << tr("Right size")
			<< tr("Left date") << tr("Middle date") << tr("Right date");
	else
		labels << tr("Left size") << tr("Right size")
			<< tr("Left date") << tr("Right date");
	m_tree->setColumnCount(labels.size());
	m_tree->setHeaderLabels(labels);
}

void FolderCompareView::start(const QString &leftDir, const QString &rightDir)
{
	start(QStringList{ leftDir, rightDir });
}

void FolderCompareView::start(const QStringList &dirs)
{
	// Options' "Include Subfolders" as Options closed with OK, for the
	// comparison of this window that comes next (CDirDoc::RefreshOptions)
	if (m_nextRecursive.has_value())
		m_recursive = *m_nextRecursive;
	m_nextRecursive.reset();
	m_sides = dirs.size();
	for (int i = 0; i < 3; ++i)
		m_roots[i] = i < m_sides ? dirs.at(i) : QString();
	// the pairwise toolbar buttons are 2-way; the 3-way operations live
	// in the context menu (the full direction matrix, like WinMerge)
	const bool twoWay = (m_sides == 2);
	m_actCopyRight->setVisible(twoWay);
	m_actCopyLeft->setVisible(twoWay);
	m_actDeleteLeft->setVisible(twoWay);
	m_actDeleteRight->setVisible(twoWay);
	m_actDeleteBoth->setVisible(twoWay);
	setupColumns();
	m_result = lm::FolderCompareResult();
	// the display filter stays, for the comparison to come; it lets go of
	// the one that is gone
	m_displayFilter.bind(m_result);
	m_tree->clear();
	m_hiddenRows = 0;
	updateActions();

	// the global file filter as it is now, its preset files read again if
	// they changed (CDirDoc::InitDiffContext), shown on the status bar
	const std::shared_ptr<FileFilterHelper> filter = lm::cloneFileFilter();
	m_fileFilter = lm::fileFilterMask();
	m_filterButton->setText(m_filterButton->fontMetrics().elidedText(
		m_fileFilter, Qt::ElideRight, 230));
	m_filterButton->setToolTip(m_fileFilter);

	m_compareMethod = lm::currentCompareMethod();
	m_methodButton->setText(lm::compareMethodName(m_compareMethod));
	m_methodButton->setEnabled(false);
	m_actTreeMode->setEnabled(m_recursive);

	m_job = std::make_shared<lm::FolderCompareJob>(m_sides);
	m_compareClock.start();
	m_status->setText(tr("Scanning\xE2\x80\xA6"));
	m_progress->setRange(0, 0); // busy until totals are known
	m_progress->setVisible(true);
	m_cancelButton->setVisible(true);
	m_cancelButton->setEnabled(true);
	m_progressTimer->start();

	auto job = m_job;
	const int method = m_compareMethod;
	const bool recursive = m_recursive;
	m_watcher.setFuture(QtConcurrent::run([dirs, recursive, job, filter, method]() {
		while (comparisonsHeld().load() && !job->abortRequested())
			QThread::msleep(5);
		return lm::compareFolders(dirs, recursive, job, filter, method);
	}));
}

void FolderCompareView::recompare()
{
	if (m_job)
		return; // already comparing
	QStringList dirs;
	for (int i = 0; i < m_sides; ++i)
	{
		if (m_roots[i].isEmpty())
			return;
		dirs.append(m_roots[i]);
	}
	// (CDirView::OnRefresh: the open folders saved)
	m_keepTreeState = true;
	start(dirs);
}

void FolderCompareView::refreshOptions()
{
	m_nextRecursive = lm::includeSubfolders();
}

bool FolderCompareView::canExpandSubfolders() const
{
	return m_actTreeMode->isChecked() && m_recursive;
}

void FolderCompareView::expandAllSubfolders()
{
	markExpandedFolders(SubfolderKind::All);
	applyExpandedFolders();
}

void FolderCompareView::expandDifferentSubfolders()
{
	markExpandedFolders(SubfolderKind::Different);
	applyExpandedFolders();
}

void FolderCompareView::expandIdenticalSubfolders()
{
	markExpandedFolders(SubfolderKind::Identical);
	applyExpandedFolders();
}

void FolderCompareView::collapseAllSubfolders()
{
	m_expandedFolders.clear();
	applyExpandedFolders();
}

/** ExpandAllSubdirs, ExpandDifferentSubdirs and ExpandIdenticalSubdirs:
    the folders of the kind open, on top of the ones that are. */
void FolderCompareView::markExpandedFolders(SubfolderKind kind)
{
	using Item = lm::FolderCompareItem;
	for (const Item &item : std::as_const(m_result.items))
	{
		if (!item.isDir || item.removed)
			continue;
		bool open = kind == SubfolderKind::All;
		if (item.engineItem != nullptr)
		{
			const DIFFCODE &code = item.engineItem->diffcode;
			if (kind == SubfolderKind::Different)
				open = code.isResultDiff() || !code.existAll();
			else if (kind == SubfolderKind::Identical)
				open = code.isResultSame();
		}
		else if (kind == SubfolderKind::Different)
			open = item.category == Item::Different || item.category == Item::LeftOnly
				|| item.category == Item::MiddleOnly || item.category == Item::RightOnly
				|| item.category == Item::MissingLeft || item.category == Item::MissingMiddle
				|| item.category == Item::MissingRight;
		else if (kind == SubfolderKind::Identical)
			open = item.category == Item::Identical;
		if (open)
			m_expandedFolders.insert(item.folder.isEmpty() ? item.name
				: item.folder + QLatin1Char('/') + item.name);
	}
}

/** The tree's folders opened and closed as they are marked. */
void FolderCompareView::applyExpandedFolders()
{
	m_applyingExpansion = true;
	for (QTreeWidgetItemIterator it(m_tree); *it != nullptr; ++it)
	{
		QTreeWidgetItem *row = *it;
		if (row->childCount() == 0)
			continue;
		const QString folder = row->data(0, RoleFolder).toString();
		const QString name = row->data(0, RoleName).toString();
		row->setExpanded(m_expandedFolders.contains(
			folder.isEmpty() ? name : folder + QLatin1Char('/') + name));
	}
	m_applyingExpansion = false;
}

void FolderCompareView::keyPressEvent(QKeyEvent *event)
{
	if (event->key() == Qt::Key_Escape && m_job && m_cancelButton->isEnabled())
	{
		m_cancelButton->click();
		event->accept();
		return;
	}
	QWidget::keyPressEvent(event);
}

bool FolderCompareView::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_tree && event->type() == QEvent::KeyPress)
	{
		// WM_CHAR's VK_RETURN: Enter, alone or with Shift (Ctrl and Alt
		// make it another character)
		auto *key = static_cast<QKeyEvent *>(event);
		if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
		{
			if (key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
			{
				// kept from the list, which would activate its item with
				// it, and passed on up the window as before
				key->ignore();
				return true;
			}
			enterPressed();
			return true;
		}
	}
	return QWidget::eventFilter(watched, event);
}

void FolderCompareView::enterPressed()
{
	QTreeWidgetItem *item = m_tree->currentItem(); // GetFocusedItem
	if (item == nullptr)
		return;
	const bool treeMode = m_recursive && m_actTreeMode->isChecked();
	if (treeMode && !item->data(0, RoleIsFile).toBool()
		&& !item->data(0, RoleParentFolder).toBool())
	{
		item->setExpanded(!item->isExpanded());
		return;
	}
	itemActivated(item, 0);
}

void FolderCompareView::updateProgress()
{
	if (!m_job)
		return;
	const int total = m_job->totalItems();
	const int done = m_job->comparedItems();
	if (total > 0)
	{
		m_progress->setRange(0, total);
		m_progress->setValue(done);
		m_status->setText(tr("Comparing\xE2\x80\xA6 %1 of %2 items").arg(done).arg(total));
	}
}

void FolderCompareView::compareFinished()
{
	// (DiffThreadCallback, as the comparison ends)
	m_elapsedMs = m_compareClock.elapsed();
	m_progressTimer->stop();
	m_progress->setVisible(false);
	m_cancelButton->setVisible(false);
	m_methodButton->setEnabled(true);
	const lm::FolderCompareResult result = m_watcher.result();
	populate(result);
	// -or: one report, as the comparison ends, before anything closes
	// LibreMerge (-noninteractive, -x)
	if (!m_reportFile.isEmpty())
	{
		lm::ReportSettings settings = lm::savedReportSettings();
		settings.file = m_reportFile;
		m_reportFile.clear();
		writeReport(settings, true);
	}
	m_job.reset();
	emit compared(!result.ok || result.aborted ? -1 : result.different + result.unique);
}

void FolderCompareView::populate(const lm::FolderCompareResult &result)
{
	const bool keepTreeState = m_keepTreeState;
	m_keepTreeState = false;
	if (!result.ok)
	{
		m_status->setText(tr("Comparison failed: %1").arg(result.error));
		return;
	}

	m_result = result;
	m_rowsRemoved = 0;
	// OnUpdateUIMessage: the subfolders of a new comparison open as
	// Options > Compare > Folder says, a refreshed one's as they were
	if (!keepTreeState)
	{
		m_expandedFolders.clear();
		switch (GetOptionsMgr()->GetInt(OPT_DIRVIEW_EXPAND_SUBDIRS))
		{
		case 1: markExpandedFolders(SubfolderKind::All); break;
		case 2: markExpandedFolders(SubfolderKind::Different); break;
		case 3: markExpandedFolders(SubfolderKind::Identical); break;
		default: break; // "Do not expand"
		}
	}
	rebuildRows();
	// results are in: move focus to the list (also keeps macOS from
	// painting its native focus treatment over the themed filter field)
	m_tree->setFocus();
	updateStatusLine();
	// OnUpdateUIMessage: in the tree, a moved item merged into another's
	// row sits in that one's folder; the list can go flat instead
	if (m_recursive && m_actTreeMode->isChecked() && m_result.mergedMovedItems
		&& lm::askSwitchFlatMode(this))
		m_actTreeMode->setChecked(false);
}

void FolderCompareView::updateStatusLine()
{
	QString text = tr("%1 item(s): %2 different, %3 unique, %4 identical")
		.arg(m_result.items.size() - m_rowsRemoved).arg(m_result.different)
		.arg(m_result.unique).arg(m_result.identical);
	if (m_hiddenRows > 0)
		text += tr(", %1 hidden by the View filters").arg(m_hiddenRows);
	if (m_result.aborted)
		text = tr("Cancelled \xE2\x80\x94 partial results. ") + text;
	m_status->setText(text);
}

/** Keep the status-line buckets in step with a row's category change,
    including rows that leave the list entirely (to = NotCompared with
    the row removed). */
void FolderCompareView::adjustCategoryCounters(
	lm::FolderCompareItem::Category from, lm::FolderCompareItem::Category to)
{
	const auto bucket = [this](lm::FolderCompareItem::Category c) -> int * {
		switch (c)
		{
		case lm::FolderCompareItem::Identical:
			return &m_result.identical;
		case lm::FolderCompareItem::Different:
		case lm::FolderCompareItem::MissingLeft:
		case lm::FolderCompareItem::MissingMiddle:
		case lm::FolderCompareItem::MissingRight:
			return &m_result.different;
		case lm::FolderCompareItem::LeftOnly:
		case lm::FolderCompareItem::MiddleOnly:
		case lm::FolderCompareItem::RightOnly:
			return &m_result.unique;
		default:
			return nullptr;
		}
	};
	if (from == to)
		return;
	if (int *fromBucket = bucket(from))
		--*fromBucket;
	if (int *toBucket = bucket(to))
		++*toBucket;
}

/** The selection operations, 2-way as before and 3-way with WinMerge's
    full direction matrix (every pairwise copy, delete per side and
    delete on all sides). Enablement follows IsItemCopyableOnTo and
    IsItemDeletableOn: the source (or deleted) side must exist on at
    least one selected row. */
void FolderCompareView::buildContextMenu(QMenu *menu)
{
	// upstream's IDR_POPUP_DIRVIEW begins with its comparisons: Compare,
	// left out when a folder is selected in a recursive comparison, as
	// this one always is
	bool folderSelected = false;
	for (QTreeWidgetItem *row : m_tree->selectedItems())
		folderSelected = folderSelected || !row->data(0, RoleIsFile).toBool();
	if (!folderSelected)
	{
		QAction *compare = menu->addAction(tr("Comp&are"));
		compare->setObjectName(QStringLiteral("compareSelection"));
		compare->setEnabled(itemsComparable(SelectionNormal) || itemsComparableIndividually());
		connect(compare, &QAction::triggered, this, [this]() { compareSelection(); });
	}
	// then, when every selected item (up to the first folder, as upstream
	// looks) is in a set of renamed or moved items, the comparisons with
	// the items of its set
	{
		const QList<QTreeWidgetItem *> rows = selectedResultRows();
		bool movedRenamed = !rows.isEmpty();
		for (QTreeWidgetItem *row : rows)
		{
			const lm::FolderCompareItem *item = resultItem(row);
			if (item == nullptr || lm::renameMoveGroup(*item) == -1)
				movedRenamed = false;
			if (!row->data(0, RoleIsFile).toBool())
				break;
		}
		if (movedRenamed)
		{
			QAction *withMoved = menu->addAction(tr("Compar&e with Renamed/Moved Items"));
			withMoved->setObjectName(QStringLiteral("compareWithRenamedMoved"));
			connect(withMoved, &QAction::triggered, this, [this]() { compareWithRenamedMoved(); });
		}
	}
	// and two items' sides of choice; three-way, upstream's "Right" of
	// these items would be the middle folder, and they are left out
	if (m_sides == 2)
	{
		QMenu *nonHorizontally = menu->addMenu(tr("Compare Non-hor&izontally"));
		const struct { const char *text; const char *name; SelectionType type; } kinds[] = {
			{ QT_TR_NOOP("First &Left with Second Left"), "compareLeft1Left2", SelectionLeft1Left2 },
			{ QT_TR_NOOP("First &Right with Second Right"), "compareRight1Right2", SelectionRight1Right2 },
			{ QT_TR_NOOP("&First Left with Second Right"), "compareLeft1Right2", SelectionLeft1Right2 },
			{ QT_TR_NOOP("&Second Left with First Right"), "compareLeft2Right1", SelectionLeft2Right1 },
		};
		for (const auto &kind : kinds)
		{
			QAction *action = nonHorizontally->addAction(tr(kind.text));
			action->setObjectName(QLatin1String(kind.name));
			action->setEnabled(itemsComparable(kind.type));
			const SelectionType type = kind.type;
			connect(action, &QAction::triggered, this, [this, type]() { openSelection(type); });
		}
	}
	menu->addSeparator();

	// upstream's "Hide Items", after Delete and Rename, for any selection
	// (OnUpdateHideFilenames)
	const auto addHideItems = [this, menu]() {
		QAction *hide = menu->addAction(tr("&Hide Items"));
		hide->setObjectName(QStringLiteral("hideItems"));
		hide->setEnabled(!m_tree->selectedItems().isEmpty());
		connect(hide, &QAction::triggered, this, [this]() { hideSelectedItems(); });
		// then upstream's Open Left, Middle and Right submenus; of them, the
		// external editor of Options > System, for a selection of files
		// there on that side (OnUpdateCtxtDirOpenWithEditor). Its
		// "Ctrl+Alt+E" is the file window's: a folder window takes no key
		menu->addSeparator();
		const QList<QTreeWidgetItem *> rows = selectedResultRows();
		const bool everyRowListed = rows.size() == m_tree->selectedItems().size();
		const struct { const char *text; const char *name; int side; bool middle; } opens[] = {
			{ QT_TR_NOOP("&Open Left"), "openLeftWithEditor", 0, false },
			{ QT_TR_NOOP("Open Midd&le"), "openMiddleWithEditor", 1, true },
			{ QT_TR_NOOP("O&pen Right"), "openRightWithEditor", m_sides - 1, false },
		};
		for (const auto &open : opens)
		{
			if (open.middle && m_sides < 3)
				continue; // (removed in a 2-way comparison, as upstream does)
			const int side = open.side;
			bool openable = !rows.isEmpty() && everyRowListed;
			for (QTreeWidgetItem *row : rows)
				openable = openable && row->data(0, RoleIsFile).toBool()
					&& !sidePath(row, side).isEmpty();
			QMenu *submenu = menu->addMenu(tr(open.text));
			QAction *withEditor = submenu->addAction(tr("With &External Editor"));
			withEditor->setObjectName(QLatin1String(open.name));
			withEditor->setEnabled(openable);
			connect(withEditor, &QAction::triggered, this, [this, side]() {
				for (QTreeWidgetItem *row : selectedResultRows())
					if (row->data(0, RoleIsFile).toBool() && !sidePath(row, side).isEmpty())
						lm::openInExternalEditor(this, sidePath(row, side));
			});
		}
	};

	// upstream's Copy submenu: to another side and to a folder picked
	// for it, each with how many of the selected items it takes
	// (CDirView::DoUpdateDirCopy, OnUpdateCtxtDirCopyTo)
	{
		const bool busy = m_job != nullptr;
		const QList<QTreeWidgetItem *> selected = m_tree->selectedItems();
		int on[3] = {};
		for (QTreeWidgetItem *row : selected)
			for (int side = 0; side < m_sides; ++side)
				on[side] += sidePath(row, side).isEmpty() ? 0 : 1;
		const int total = static_cast<int>(selected.size());
		QMenu *copy = menu->addMenu(tr("&Copy"));
		copy->setObjectName(QStringLiteral("copyMenu"));
		for (const CopyItemText &item : kCopyItems)
		{
			// the sides of this comparison, by upstream's SIDE_TYPE
			int src = -1, dst = -1;
			for (int side = 0; side < m_sides; ++side)
			{
				if (sideType(side) == item.source)
					src = side;
				if (sideType(side) == item.target)
					dst = side;
			}
			if (src < 0 || (item.target != 3 && dst < 0))
				continue;
			const int count = on[src];
			QAction *action = copy->addAction(count == total
				? tr(item.all).arg(count) : tr(item.some).arg(count).arg(total));
			action->setObjectName(QLatin1String(item.name));
			action->setEnabled(!busy && count > 0);
			if (item.target == 3)
				connect(action, &QAction::triggered, this, [this, src]() { copySelectedTo(src); });
			else
				connect(action, &QAction::triggered, this,
					[this, src, dst]() { copySelected(src, dst); });
		}
	}

	if (m_sides == 2)
	{
		menu->addSeparator();
		menu->addAction(m_actDeleteLeft);
		menu->addAction(m_actDeleteRight);
		menu->addAction(m_actDeleteBoth);
		addHideItems();
		return;
	}

	const bool busy = m_job != nullptr;
	bool anySide[3] = {};
	bool anyAllSides = false;
	for (QTreeWidgetItem *row : m_tree->selectedItems())
	{
		bool all = true;
		for (int i = 0; i < 3; ++i)
		{
			const bool has = !sidePath(row, i).isEmpty();
			anySide[i] = anySide[i] || has;
			all = all && has;
		}
		anyAllSides = anyAllSides || all;
	}

	menu->addSeparator();
	for (int side = 0; side < 3; ++side)
	{
		QAction *action = menu->addAction(
			tr("Delete %1").arg(sideName(side)));
		action->setEnabled(!busy && anySide[side]);
		connect(action, &QAction::triggered, this,
			[this, side]() { deleteSelected({ side }); });
	}
	QAction *deleteAll = menu->addAction(tr("Delete all sides"));
	deleteAll->setEnabled(!busy && anyAllSides);
	connect(deleteAll, &QAction::triggered, this,
		[this]() { deleteSelected({ 0, 1, 2 }); });
	addHideItems();
}

void FolderCompareView::copyRowForTest(const QString &name, int sourceSide,
	int targetSide)
{
	if (QTreeWidgetItem *row = findRowByName(name))
		copyRows({ row }, sourceSide, targetSide);
}

void FolderCompareView::copyRowsToForTest(const QStringList &names,
	int sourceSide, const QString &destination)
{
	QList<QTreeWidgetItem *> rows;
	for (const QString &name : names)
		if (QTreeWidgetItem *row = findRowByName(name))
			rows.append(row);
	copyRowsTo(rows, sourceSide, destination);
}

void FolderCompareView::setDestinationChooserForTest(
	std::function<QString(const QString &title, const QString &start)> chooser)
{
	destinationChooser() = std::move(chooser);
}

void FolderCompareView::deleteRowForTest(const QString &name,
	const QList<int> &sides)
{
	if (QTreeWidgetItem *row = findRowByName(name))
		deleteRows({ row }, sides);
}

QTreeWidgetItem *FolderCompareView::findRowByName(const QString &name) const
{
	for (QTreeWidgetItemIterator it(m_tree); *it != nullptr; ++it)
		if ((*it)->data(0, RoleName).toString() == name)
			return *it;
	return nullptr;
}

void FolderCompareView::activateRowForTest(const QString &name)
{
	if (QTreeWidgetItem *row = findRowByName(name))
		itemActivated(row, 0);
}

void FolderCompareView::setCurrentRowForTest(const QString &name)
{
	if (QTreeWidgetItem *row = findRowByName(name))
		m_tree->setCurrentItem(row);
}

bool FolderCompareView::rowExpandedForTest(const QString &name) const
{
	QTreeWidgetItem *row = findRowByName(name);
	return row != nullptr && row->isExpanded();
}

int FolderCompareView::rowCategoryForTest(const QString &name) const
{
	QTreeWidgetItem *row = findRowByName(name);
	return row != nullptr ? row->data(0, RoleCategory).toInt() : -1;
}

QIcon FolderCompareView::rowIconForTest(const QString &name) const
{
	const QTreeWidgetItem *row = findRowByName(name);
	return row != nullptr ? row->icon(ColName) : QIcon();
}

QString FolderCompareView::rowResultForTest(const QString &name) const
{
	QTreeWidgetItem *row = findRowByName(name);
	return row != nullptr ? row->text(ColResult) : QString();
}

QString FolderCompareView::compareMethodTextForTest() const
{
	return m_methodButton->text();
}

bool FolderCompareView::savedShowFilter(ShowFilter filter)
{
	const auto &option = kShowFilterOptions[filter];
	return QSettings().value(QLatin1String(option.key), option.fallback).toBool();
}

/** WinMerge's CDirView::OnOptionsShow*: save the option and redisplay. */
void FolderCompareView::setShowFilter(ShowFilter filter, bool on)
{
	QSettings().setValue(QLatin1String(kShowFilterOptions[filter].key), on);
	setShowFilterForTest(filter, on);
}

void FolderCompareView::setShowFilterForTest(ShowFilter filter, bool on)
{
	m_show[filter] = on;
	applyShowFilters();
}

bool FolderCompareView::rowShownForTest(const QString &name) const
{
	QTreeWidgetItem *row = findRowByName(name);
	for (QTreeWidgetItem *item = row; item != nullptr; item = item->parent())
		if (item->isHidden())
			return false;
	return row != nullptr;
}

/** Hide the rows WinMerge's IsShowable leaves out. A row changed later by
    a copy or a save keeps its place until the next redisplay, as upstream
    only repaints such an item (UpdateDiffItemStatus). */
void FolderCompareView::applyShowFilters()
{
	const bool treeMode = m_actTreeMode->isChecked();
	// the flat list of a comparison with its subfolders has no row for a
	// folder on every side, its files carrying its place: RedisplayChildren
	// adds an item only for !m_bRecursive || !isDirectory() || !existAll()
	const auto unlisted = [this, treeMode](const lm::FolderCompareItem *item) {
		if (treeMode || !m_recursive || item == nullptr || !item->isDir)
			return false;
		for (int side = 0; side < m_result.sides; ++side)
			if (item->path[side].isEmpty())
				return false;
		return true;
	};
	// the display filter asks the engine about the items of this
	// comparison (Redisplay hands it the context every time)
	m_displayFilter.bind(m_result);
	if (treeMode)
	{
		// children first: a folder that fails its own filter still shows
		// when something inside it does
		std::function<bool(QTreeWidgetItem *)> apply = [&](QTreeWidgetItem *row) {
			bool anyChildShown = false;
			for (int i = 0; i < row->childCount(); ++i)
				anyChildShown = apply(row->child(i)) || anyChildShown;
			const bool shown = rowShowable(row, true, anyChildShown);
			row->setHidden(!shown);
			return shown;
		};
		for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
			apply(m_tree->topLevelItem(i));
	}
	else
	{
		// the flat list has no folder above a row to hide it with, but
		// upstream goes down the item tree here too and into a folder only
		// when the folder is showable (RedisplayChildren): an item needs
		// every folder above it to be. A folder the display filter leaves
		// out is still showable when a folder inside it is (IsShowable)
		const int count = static_cast<int>(m_result.items.size());
		std::vector<QTreeWidgetItem *> rows(count, nullptr);
		for (QTreeWidgetItemIterator it(m_tree); *it != nullptr; ++it)
		{
			const QVariant place = (*it)->data(0, RoleItemIndex);
			if (place.isValid() && place.toInt() >= 0 && place.toInt() < count)
				rows[place.toInt()] = *it;
		}
		// a folder comes before what is in it: from the last item to the
		// first, each folder finds its own already looked at
		std::vector<char> showable(count, 1);
		std::vector<char> folderInside(count, 0);
		for (int i = count - 1; i >= 0; --i)
		{
			QTreeWidgetItem *row = rows[i];
			if (row == nullptr)
				continue; // gone from every side since the comparison
			showable[i] = rowShowable(row, false, folderInside[i] != 0) ? 1 : 0;
			const int parent = m_result.items.at(i).parent;
			if (showable[i] && parent >= 0 && !row->data(0, RoleIsFile).toBool())
				folderInside[parent] = 1;
		}
		for (int i = 0; i < count; ++i)
		{
			const int parent = m_result.items.at(i).parent;
			if (parent >= 0 && !showable[parent])
				showable[i] = 0;
			if (rows[i] != nullptr)
				rows[i]->setHidden(!showable[i] || unlisted(&m_result.items.at(i)));
		}
	}

	// result items left out, directly or under a hidden folder. They leave
	// the selection too: upstream builds its list again without them, and a
	// copy or a delete must not reach what is not on show
	m_hiddenRows = 0;
	for (QTreeWidgetItemIterator it(m_tree); *it != nullptr; ++it)
	{
		bool hidden = false;
		for (QTreeWidgetItem *row = *it; row != nullptr && !hidden; row = row->parent())
			hidden = row->isHidden();
		if (!hidden)
			continue;
		(*it)->setSelected(false);
		// not a node made for the tree, nor a folder the flat list leaves out
		if ((*it)->data(0, RoleCategory).isValid() && !unlisted(resultItem(*it)))
			++m_hiddenRows;
	}
	if (!m_job)
		updateStatusLine();
}

/** IsShowable (DirActions.cpp) over a row's data, with the display
    filter asked last and only for a row the View filters let through.
    Folders filter by result only in tree mode: in the flat list a
    folder's files carry their own results. insideShown tells that
    something inside a folder is showable: any of its items in the tree,
    a folder among them in the flat list. */
bool FolderCompareView::rowShowable(QTreeWidgetItem *row, bool treeMode,
	bool insideShown) const
{
	using Item = lm::FolderCompareItem;
	if (row->data(0, RoleParentFolder).toBool())
		return true;
	// a hidden item stays out before anything else is asked, and what is
	// in a hidden folder with it (ViewCustomFlags::HIDDEN)
	if (!m_hiddenSet.isEmpty() && m_hiddenSet.contains(rowRelativePath(row)))
		return false;
	const QVariant categoryData = row->data(0, RoleCategory);
	if (!categoryData.isValid())
		return insideShown; // folder node synthesized for the tree
	const auto category = static_cast<Item::Category>(categoryData.toInt());
	const bool isDir = !row->data(0, RoleIsFile).toBool();
	const auto passesDisplayFilter = [this, row]() {
		if (m_displayFilter.isEmpty())
			return true;
		const lm::FolderCompareItem *item = resultItem(row);
		return item == nullptr || m_displayFilter.includes(*item);
	};

	// skipped is a super-flag: shown whenever skipped items are, and then
	// by the display filter alone
	if (category == Item::Skipped)
		return m_show[ShowSkipped] && passesDisplayFilter();

	// side filters
	switch (category)
	{
	case Item::LeftOnly: if (!m_show[ShowUniqueLeft]) return false; break;
	case Item::MiddleOnly: if (!m_show[ShowUniqueMiddle]) return false; break;
	case Item::RightOnly: if (!m_show[ShowUniqueRight]) return false; break;
	case Item::MissingLeft: if (!m_show[ShowMissingLeftOnly]) return false; break;
	case Item::MissingMiddle: if (!m_show[ShowMissingMiddleOnly]) return false; break;
	case Item::MissingRight: if (!m_show[ShowMissingRightOnly]) return false; break;
	default: break;
	}
	if (isDir && !treeMode)
		return passesDisplayFilter() || insideShown;

	// file type filter
	if (!isDir && !m_show[ShowBinaries] && static_cast<Item::FileType>(
			row->data(0, RoleFileType).toInt()) == Item::BinaryFiles)
		return false;

	// result filters; an identical folder hides with its contents
	if (category == Item::Identical && !m_show[ShowIdentical])
		return false;
	bool shown = true;
	if (category == Item::Different || category == Item::MissingLeft
		|| category == Item::MissingMiddle || category == Item::MissingRight)
	{
		switch (static_cast<Item::ThreeWayInfo>(row->data(0, RoleThreeWay).toInt()))
		{
		case Item::MiddleRightIdentical: shown = m_show[ShowDifferentLeftOnly]; break;
		case Item::LeftRightIdentical: shown = m_show[ShowDifferentMiddleOnly]; break;
		case Item::LeftMiddleIdentical: shown = m_show[ShowDifferentRightOnly]; break;
		case Item::NoInfo: shown = m_show[ShowDifferent]; break;
		}
	}
	if (isDir)
		return (shown && passesDisplayFilter()) || insideShown;
	return shown && passesDisplayFilter();
}

QString FolderCompareView::rowRelativePath(const QTreeWidgetItem *row)
{
	const QString folder = row->data(0, RoleFolder).toString();
	const QString name = row->data(0, RoleName).toString();
	return folder.isEmpty() ? name : folder + QLatin1Char('/') + name;
}

void FolderCompareView::hideSelectedItems()
{
	// from the last selected item to the first (SelRevBegin), folders the
	// tree made up included: each is an item of upstream's list
	QList<QTreeWidgetItem *> rows;
	for (QTreeWidgetItemIterator it(m_tree, QTreeWidgetItemIterator::Selected);
		*it != nullptr; ++it)
		if (!(*it)->data(0, RoleParentFolder).toBool())
			rows.prepend(*it);
	for (QTreeWidgetItem *row : rows)
	{
		const QString path = rowRelativePath(row);
		if (m_hiddenSet.contains(path))
			continue;
		m_hiddenItems.append(path);
		m_hiddenSet.insert(path);
	}
	if (!rows.isEmpty())
		applyShowFilters();
}

void FolderCompareView::showHiddenItems()
{
	m_hiddenItems.clear();
	m_hiddenSet.clear();
	applyShowFilters();
}

void FolderCompareView::setHiddenItems(const QStringList &items)
{
	m_hiddenItems.clear();
	m_hiddenSet.clear();
	for (const QString &item : items)
	{
		if (m_hiddenSet.contains(item))
			continue;
		m_hiddenItems.append(item);
		m_hiddenSet.insert(item);
	}
	if (m_tree->topLevelItemCount() > 0)
		applyShowFilters();
}

const lm::FolderCompareItem *FolderCompareView::resultItem(
	const QTreeWidgetItem *row) const
{
	const QVariant place = row->data(0, RoleItemIndex);
	if (!place.isValid() || place.toInt() < 0 || place.toInt() >= m_result.items.size())
		return nullptr;
	return &m_result.items.at(place.toInt());
}

lm::FolderCompareItem *FolderCompareView::resultItem(const QTreeWidgetItem *row)
{
	const QVariant place = row->data(0, RoleItemIndex);
	if (!place.isValid() || place.toInt() < 0 || place.toInt() >= m_result.items.size())
		return nullptr;
	return &m_result.items[place.toInt()];
}

// --- WinMerge's display filter bar ---

void FolderCompareView::ensureFilterBar()
{
	if (m_filterBar != nullptr)
		return;
	m_filterBar = new DisplayFilterBar(DisplayFilterBar::Items, this);
	// under the toolbar, above the list
	m_layout->insertWidget(1, m_filterBar);
	connect(m_filterBar, &DisplayFilterBar::applyRequested, this,
		&FolderCompareView::applyDisplayFilter);
	connect(m_filterBar, &DisplayFilterBar::closeRequested, this,
		&FolderCompareView::closeDisplayFilterBar);
}

/** CDirFrame::HideFilterBar: the bar goes away; the filter it applied
    stays in use. */
void FolderCompareView::hideFilterBar()
{
	if (m_filterBar == nullptr)
		return;
	m_filterBar->hide();
	m_filterBar->deleteLater(); // it may be the one asking
	m_filterBar = nullptr;
}

/** CDirFrame::OnDisplayFilterBarClose. */
void FolderCompareView::closeDisplayFilterBar()
{
	hideFilterBar();
	m_tree->setFocus();
}

void FolderCompareView::showDisplayFilterBar()
{
	ensureFilterBar();
	if (!m_displayFilter.isEmpty())
		m_filterBar->setFilterText(m_displayFilter.mask());
	m_filterBar->focusField();
}

void FolderCompareView::toggleDisplayFilterBar()
{
	if (m_filterBar == nullptr)
		ensureFilterBar();
	else
		hideFilterBar();
}

void FolderCompareView::applyDisplayFilter()
{
	if (m_filterBar == nullptr)
		return;
	QGuiApplication::setOverrideCursor(Qt::WaitCursor);
	// the text as it is typed: saving it reads the list again, which puts
	// its latest entry in the field
	const QString text = m_filterBar->filterText();
	m_filterBar->saveFilterText();
	m_displayFilter.setMask(text);
	if (!m_displayFilter.mask().isEmpty() && m_displayFilter.errors().isEmpty())
		m_filterBar->setFilterApplied(true);
	applyShowFilters();
	m_tree->setFocus();
	QGuiApplication::restoreOverrideCursor();
}

void FolderCompareView::setDisplayFileFilter(const QString &filter)
{
	m_displayFilter.setMask(filter);
}

void FolderCompareView::syncDisplayFileFilterUI()
{
	ensureFilterBar();
	m_filterBar->setFilterText(m_displayFilter.mask());
	// CBN_EDITCHANGE: the field checked and no longer applied
	m_filterBar->setFilterApplied(false);
	if (!m_displayFilter.mask().isEmpty() && m_displayFilter.errors().isEmpty())
		m_filterBar->setFilterApplied(true);
}

QString FolderCompareView::columnRegistryName(int column) const
{
	switch (column)
	{
	case ColName: return QStringLiteral("Name");
	case ColFolder: return QStringLiteral("Path");
	case ColResult: return QStringLiteral("Status");
	default: break;
	}
	for (int side = 0; side < m_sides; ++side)
	{
		const QChar letter = QLatin1Char(m_sides == 3 ? "LMR"[side] : "LR"[side]);
		if (column == colSize(side))
			return letter + QStringLiteral("size");
		if (column == colDate(side))
			return letter + QStringLiteral("mtime");
	}
	return QString();
}

/** CDirView::HeaderContextMenu. Upstream's menu starts with "Customize
    Columns...", which this list does not have: "Filter by This Column"
    is all of it. */
bool FolderCompareView::buildHeaderMenu(QMenu *menu, int column)
{
	FileFilterMenu *filter = FileFilterMenu::appendColumnFilter(menu,
		columnRegistryName(column), m_sides >= 3);
	if (filter == nullptr)
		return false;
	filter->setDialogParent(this);
	// CDirView::OnFilterMenuCommand: the condition joins what the bar's
	// field holds when the bar is open, the filter in use otherwise; the
	// bar then shows the result, which is applied at once
	filter->setMaskSource([this]() {
		return m_filterBar != nullptr ? m_filterBar->filterText() : m_displayFilter.mask();
	});
	connect(filter, &FileFilterMenu::maskChosen, this, [this](const QString &mask) {
		m_displayFilter.setMask(mask);
		showDisplayFilterBar();
		applyDisplayFilter();
	});
	return true;
}

/** A file comparison opened from here saved its files: bring the row in
    line without a rescan, WinMerge's CDirDoc::UpdateChangedItem. The
    3-way identical-pair suffix is dropped (the diff count alone cannot
    tell which pair matches); a recompare restores it. */
void FolderCompareView::updateSavedItem(const QStringList &paths,
	int significantDiffs)
{
	if (paths.size() != m_sides)
		return;
	for (QTreeWidgetItemIterator it(m_tree); *it != nullptr; ++it)
	{
		QTreeWidgetItem *row = *it;
		bool match = true;
		for (int i = 0; i < m_sides && match; ++i)
			match = sidePath(row, i) == paths.at(i);
		if (!match)
			continue;

		for (int i = 0; i < m_sides; ++i)
		{
			const QFileInfo info(paths.at(i));
			row->setText(colSize(i), info.exists()
				? sizeText(info.size()) : QString());
			row->setText(colDate(i), info.exists()
				? dateText(info.lastModified()) : QString());
		}
		const auto oldCategory = static_cast<lm::FolderCompareItem::Category>(
			row->data(0, RoleCategory).toInt());
		const lm::FolderCompareItem::Category newCategory = significantDiffs == 0
			? lm::FolderCompareItem::Identical
			: lm::FolderCompareItem::Different;
		setRowCategory(row, newCategory, lm::FolderCompareItem::NoInfo, false);
		// the result's item too, which the list is rebuilt from (a theme
		// or a tree mode change), and the engine's, which the display
		// filter goes by
		if (lm::FolderCompareItem *item = resultItem(row))
		{
			bool exists[3] = {};
			for (int i = 0; i < m_sides; ++i)
			{
				const QFileInfo info(paths.at(i));
				exists[i] = info.exists();
				item->size[i] = exists[i] ? info.size() : -1;
				item->mtime[i] = exists[i] ? info.lastModified() : QDateTime();
			}
			item->category = newCategory;
			item->threeWay = lm::FolderCompareItem::NoInfo;
			lm::updateEngineItem(m_result, *item, exists, newCategory, significantDiffs);
		}
		if (oldCategory != newCategory)
		{
			adjustCategoryCounters(oldCategory, newCategory);
			updateStatusLine();
		}
		return;
	}
}

void FolderCompareView::rebuildRows()
{
	// the tree is for a comparison with its subfolders
	const bool treeMode = m_recursive && m_actTreeMode->isChecked();
	m_tree->clear();
	m_tree->setRootIsDecorated(treeMode);
	m_tree->setColumnHidden(ColFolder, treeMode);
	if (!m_result.ok)
		return;

	m_tree->setSortingEnabled(false);
	QHash<QString, QTreeWidgetItem *> folderNodes;
	// the rows of the folder items, by their place: an item goes in its
	// folder's row as the engine has it in that folder, which a merged
	// rename or move gives a name or a place of one side only
	QHash<int, QTreeWidgetItem *> folderRows;
	for (int place = 0; place < m_result.items.size(); ++place)
	{
		// what a delete took from every side is gone, and what was in it
		// (a folder comes before its items)
		const lm::FolderCompareItem &listed = m_result.items.at(place);
		if (listed.removed
			|| (listed.parent >= 0 && m_result.items.at(listed.parent).removed))
		{
			if (!listed.removed)
				m_result.items[place].removed = true;
			continue;
		}
		const lm::FolderCompareItem &item = m_result.items.at(place);
		QTreeWidgetItem *row = nullptr;
		if (treeMode)
		{
			const QString relPath = item.folder.isEmpty()
				? item.name : item.folder + QLatin1Char('/') + item.name;
			if (item.isDir)
				row = folderNodes.value(relPath); // placeholder made earlier
			if (row == nullptr)
			{
				QTreeWidgetItem *parent = folderRows.value(item.parent);
				if (parent == nullptr)
					parent = folderNode(item.folder, folderNodes);
				row = parent != nullptr
					? new FolderRow(parent) : new FolderRow(m_tree);
			}
			if (item.isDir)
			{
				folderNodes.insert(relPath, row);
				folderRows.insert(place, row);
			}
		}
		else
		{
			row = new FolderRow(m_tree);
		}
		row->setData(0, RoleItemIndex, place);
		fillRow(row, item);
	}
	// without the subfolders, ".." goes up to the parent folders, when
	// they are there, and is there disabled at an archive's root
	// (AddSpecialItems, AddParentFolderItem)
	QStringList parents;
	const Upward upward = m_recursive ? Upward::Never : upwardDirectory(&parents);
	if (upward != Upward::Never)
	{
		auto *up = new FolderRow(m_tree);
		up->setText(ColName, QStringLiteral(".."));
		// DIFFIMG_DIRUP, DIFFIMG_DIRUP_DISABLE
		const lm::DiffImage upImage = upward == Upward::No
			? lm::DiffImage::DirUpDisable : lm::DiffImage::DirUp;
		up->setIcon(ColName, lm::diffImage(upImage));
		up->setData(0, RoleImage, static_cast<int>(upImage));
		up->setData(0, RoleParentFolder, true);
		up->setData(0, RoleIsFile, false);
		up->setData(0, RoleName, QStringLiteral(".."));
	}
	m_tree->setSortingEnabled(true);
	m_tree->sortByColumn(treeMode ? ColName : ColFolder, Qt::AscendingOrder);
	if (treeMode)
		applyExpandedFolders();
	applyShowFilters();
	for (int col = 0; col < colCount(); ++col)
		m_tree->resizeColumnToContents(col);
	updateActions();
}

/** Tree-mode parent node for a relative folder path (nullptr = top level),
    synthesizing plain folder rows the comparison result did not list. */
QTreeWidgetItem *FolderCompareView::folderNode(const QString &folder,
	QHash<QString, QTreeWidgetItem *> &nodes)
{
	if (folder.isEmpty())
		return nullptr;
	if (QTreeWidgetItem *existing = nodes.value(folder))
		return existing;

	const int slash = folder.lastIndexOf(QLatin1Char('/'));
	const QString parentFolder = slash < 0 ? QString() : folder.left(slash);
	const QString name = slash < 0 ? folder : folder.mid(slash + 1);
	QTreeWidgetItem *parent = folderNode(parentFolder, nodes);
	auto *row = parent != nullptr
		? new FolderRow(parent) : new FolderRow(m_tree);
	row->setText(ColName, name);
	row->setText(ColFolder, parentFolder);
	row->setIcon(ColName, lm::diffImage(lm::DiffImage::Dir));
	row->setData(0, RoleImage, static_cast<int>(lm::DiffImage::Dir));
	for (int i = 0; i < m_sides; ++i)
	{
		const QString path = m_roots[i] + QLatin1Char('/') + folder;
		const bool exists = QFileInfo(path).isDir();
		const int role = i == 0 ? int(RoleLeftPath)
			: (m_sides == 3 && i == 1) ? int(RoleMiddlePath) : int(RoleRightPath);
		row->setData(0, role, exists ? path : QString());
	}
	row->setData(0, RoleIsFile, false);
	row->setData(0, RoleFolder, parentFolder);
	row->setData(0, RoleName, name);
	nodes.insert(folder, row);
	return row;
}

QString FolderCompareView::sidePath(QTreeWidgetItem *row, int side) const
{
	const int role = side == 0 ? int(RoleLeftPath)
		: (m_sides == 3 && side == 1) ? int(RoleMiddlePath) : int(RoleRightPath);
	return row->data(0, role).toString();
}

/** The path this row has (or would have) on the given side. */
QString FolderCompareView::intendedSidePath(QTreeWidgetItem *row, int side) const
{
	const QString existing = sidePath(row, side);
	if (!existing.isEmpty())
		return existing;
	QString path = m_roots[side];
	const QString folder = row->data(0, RoleFolder).toString();
	if (!folder.isEmpty())
		path += QLatin1Char('/') + folder;
	return path + QLatin1Char('/') + row->data(0, RoleName).toString();
}

void FolderCompareView::updateActions()
{
	const bool hasSelection = !m_tree->selectedItems().isEmpty();
	const bool busy = m_job != nullptr;
	if (m_sides == 3)
	{
		// the pairwise toolbar buttons are hidden in 3-way; the full
		// direction matrix lives in the context menu, built on demand
		return;
	}
	bool anyLeft = false, anyRight = false;
	for (QTreeWidgetItem *row : m_tree->selectedItems())
	{
		anyLeft = anyLeft || !sidePath(row, 0).isEmpty();
		anyRight = anyRight || !sidePath(row, 1).isEmpty();
	}
	m_actCopyRight->setEnabled(hasSelection && !busy && anyLeft);
	m_actCopyLeft->setEnabled(hasSelection && !busy && anyRight);
	m_actDeleteLeft->setEnabled(hasSelection && !busy && anyLeft);
	m_actDeleteRight->setEnabled(hasSelection && !busy && anyRight);
	m_actDeleteBoth->setEnabled(hasSelection && !busy && (anyLeft || anyRight));
}

/** Bring a row in line with the disk after a copy or delete, following
    WinMerge's UpdateDiffAfterOperation: existence drives the side-only
    and missing-on-one-side texts; when every side still exists, 2-way
    marks the pair identical (the copy just made it so) while 3-way
    reports nothing (NOCMP), because a pairwise copy says nothing about
    the third side. A recompare resolves the unknowns. */
void FolderCompareView::updateRowFromDisk(QTreeWidgetItem *row)
{
	const auto oldCategory = static_cast<lm::FolderCompareItem::Category>(
		row->data(0, RoleCategory).toInt());
	QString paths[3];
	QFileInfo infos[3];
	bool exists[3] = {};
	int existCount = 0;
	bool isDir = false;
	for (int i = 0; i < m_sides; ++i)
	{
		paths[i] = intendedSidePath(row, i);
		infos[i] = QFileInfo(paths[i]);
		exists[i] = infos[i].exists();
		existCount += exists[i] ? 1 : 0;
		isDir = isDir || (exists[i] && infos[i].isDir());
	}

	for (int i = 0; i < m_sides; ++i)
	{
		const int role = i == 0 ? int(RoleLeftPath)
			: (m_sides == 3 && i == 1) ? int(RoleMiddlePath) : int(RoleRightPath);
		row->setData(0, role, exists[i] ? paths[i] : QString());
		row->setText(colSize(i), exists[i] && !isDir
			? sizeText(infos[i].size()) : QString());
		row->setText(colDate(i), exists[i]
			? dateText(infos[i].lastModified()) : QString());
	}

	// the result's item too, which the list is rebuilt from (a theme or a
	// tree mode change), and the engine's, which the display filter goes by
	lm::FolderCompareItem *item = resultItem(row);
	if (item != nullptr)
	{
		for (int i = 0; i < m_sides; ++i)
		{
			item->path[i] = exists[i] ? paths[i] : QString();
			item->size[i] = exists[i] && !isDir ? infos[i].size() : -1;
			item->mtime[i] = exists[i] ? infos[i].lastModified() : QDateTime();
		}
		item->threeWay = lm::FolderCompareItem::NoInfo;
	}

	if (existCount == 0)
	{
		if (item != nullptr)
		{
			item->removed = true;
			lm::updateEngineItem(m_result, *item, exists,
				lm::FolderCompareItem::NotCompared);
			// (gone from the list: out of its set, as upstream's item)
			lm::removeFromRenameMoveGroup(m_result, *item);
		}
		adjustCategoryCounters(oldCategory, lm::FolderCompareItem::NotCompared);
		++m_rowsRemoved;
		updateStatusLine();
		delete row;
		return;
	}

	lm::FolderCompareItem::Category category;
	if (m_sides == 2)
	{
		if (!exists[1])
			category = lm::FolderCompareItem::LeftOnly;
		else if (!exists[0])
			category = lm::FolderCompareItem::RightOnly;
		else
			category = lm::FolderCompareItem::Identical; // post-copy state
	}
	else if (existCount == 1)
	{
		category = exists[0] ? lm::FolderCompareItem::LeftOnly
			: exists[1] ? lm::FolderCompareItem::MiddleOnly
			            : lm::FolderCompareItem::RightOnly;
	}
	else if (existCount == 2)
	{
		category = !exists[0] ? lm::FolderCompareItem::MissingLeft
			: !exists[1] ? lm::FolderCompareItem::MissingMiddle
			             : lm::FolderCompareItem::MissingRight;
	}
	else
	{
		category = lm::FolderCompareItem::NotCompared;
	}
	// (the engine's item first: the name and the set's text go by which
	// sides it is on)
	if (item != nullptr)
	{
		item->category = category;
		lm::updateEngineItem(m_result, *item, exists, category);
		row->setText(ColName, lm::itemNameText(m_result, *item));
	}
	setRowCategory(row, category, lm::FolderCompareItem::NoInfo, isDir);
	adjustCategoryCounters(oldCategory, category);
	updateStatusLine();
}

/** Localized side name for confirmation texts and menu labels. */
QString FolderCompareView::sideName(int side) const
{
	if (m_sides == 3)
	{
		switch (side)
		{
		case 0: return tr("left");
		case 1: return tr("middle");
		default: return tr("right");
		}
	}
	return side == 0 ? tr("left") : tr("right");
}

int FolderCompareView::sideType(int side) const
{
	return m_sides == 3 ? side : (side == 0 ? 0 : 2);
}

void FolderCompareView::copySelected(int sourceSide, int targetSide)
{
	QList<QTreeWidgetItem *> rows;
	for (QTreeWidgetItem *row : m_tree->selectedItems())
	{
		if (!sidePath(row, sourceSide).isEmpty())
			rows.append(row);
	}
	if (rows.isEmpty())
		return;

	const QString direction = sideName(sourceSide)
		+ QString::fromUtf8(" \xE2\x86\x92 ") + sideName(targetSide);
	// what is written over goes to the Trash, or is gone, as Options >
	// System's "Use Recycle Bin" says
	const QString question = lm::useRecycleBin()
		? tr("Copy %n item(s) (%1)? Overwritten files go to the Trash.", nullptr, rows.size())
		: tr("Copy %n item(s) (%1)? Overwritten files are deleted.", nullptr, rows.size());
	if (lm::question(this, tr("LibreMerge"), question.arg(direction)) != QMessageBox::Yes)
		return;

	copyRows(rows, sourceSide, targetSide);
}

void FolderCompareView::copyRows(const QList<QTreeWidgetItem *> &rows,
	int sourceSide, int targetSide)
{
	// FileActionScript::CreateOperationsScripts: before anything is
	// copied, each file to be written over is backed up, when Options >
	// Backup Files asks for it in folder comparisons (a folder's files are
	// not); a backup that fails and is not gone past copies nothing
	for (QTreeWidgetItem *row : rows)
	{
		if (QFileInfo(sidePath(row, sourceSide)).isDir())
			continue;
		if (!lm::createBackup(this, true, intendedSidePath(row, targetSide)))
		{
			lm::showError(this, tr("Error backing up file"));
			return;
		}
	}

	int failures = 0;
	for (QTreeWidgetItem *row : rows)
	{
		const QString src = sidePath(row, sourceSide);
		const QString dst = intendedSidePath(row, targetSide);
		if (lm::copyRecursively(src, dst))
			updateRowFromDisk(row);
		else
			++failures;
	}
	if (failures > 0)
		lm::warning(this, tr("LibreMerge"),
			tr("%n item(s) could not be copied.", nullptr, failures));
	refreshRenameMoveRows();
	updateActions();
}

void FolderCompareView::copySelectedTo(int sourceSide)
{
	QList<QTreeWidgetItem *> rows;
	for (QTreeWidgetItem *row : m_tree->selectedItems())
		if (!sidePath(row, sourceSide).isEmpty())
			rows.append(row);
	if (rows.isEmpty())
		return;

	// DoDirActionTo: the folder, from the last one copied into
	const int type = sideType(sourceSide);
	const QString title = type == 0 ? tr("Left Side - Select Destination Folder:")
		: type == 1 ? tr("Middle Side - Select Destination Folder:")
		: tr("Right Side - Select Destination Folder:");
	const QString destination = destinationChooser()
		? destinationChooser()(title, m_lastCopyFolder)
		: QFileDialog::getExistingDirectory(this, title, m_lastCopyFolder);
	if (destination.isEmpty())
		return;
	m_lastCopyFolder = destination;
	// in the sandbox, what Qt was given for it, for the copies
	lm::holdAccess(destination);

	// ConfirmAndPerformActions: the question of a copy to another side,
	// the folder in place of the side
	const QString direction = sideName(sourceSide)
		+ QString::fromUtf8(" \xE2\x86\x92 ") + QDir::toNativeSeparators(destination);
	const QString question = lm::useRecycleBin()
		? tr("Copy %n item(s) (%1)? Overwritten files go to the Trash.", nullptr, rows.size())
		: tr("Copy %n item(s) (%1)? Overwritten files are deleted.", nullptr, rows.size());
	if (lm::question(this, tr("LibreMerge"), question.arg(direction)) != QMessageBox::Yes)
		return;

	copyRowsTo(rows, sourceSide, destination);
}

void FolderCompareView::copyRowsTo(const QList<QTreeWidgetItem *> &rows,
	int sourceSide, const QString &destination)
{
	// CopyOrMoveItemTo: each item by its name in the folder, a folder
	// with all it holds; a file to be written over backed up first, as a
	// copy to a side does
	QStringList sources, targets;
	for (QTreeWidgetItem *row : rows)
	{
		const QString src = sidePath(row, sourceSide);
		if (src.isEmpty())
			continue;
		const QString dst = QDir(destination).filePath(QFileInfo(src).fileName());
		if (sources.contains(src) && targets.contains(dst))
			continue; // FileActionScript::RemoveDuplicates
		sources.append(src);
		targets.append(dst);
	}
	for (int i = 0; i < sources.size(); ++i)
	{
		if (QFileInfo(sources.at(i)).isDir())
			continue;
		if (!lm::createBackup(this, true, targets.at(i)))
		{
			lm::showError(this, tr("Error backing up file"));
			return;
		}
	}

	int failures = 0;
	for (int i = 0; i < sources.size(); ++i)
	{
		// the shell's copy refuses an item onto itself and a folder into
		// itself; here the first would send the item to the Trash and the
		// second would never end
		const QString src = QFileInfo(sources.at(i)).canonicalFilePath();
		const QString dstFolder = QFileInfo(destination).canonicalFilePath();
		const QString dst = dstFolder + QLatin1Char('/') + QFileInfo(src).fileName();
		if (src.isEmpty() || dstFolder.isEmpty() || dst == src
			|| (QFileInfo(src).isDir() && (dstFolder + QLatin1Char('/')).startsWith(src + QLatin1Char('/'))))
		{
			++failures;
			continue;
		}
		if (!lm::copyRecursively(sources.at(i), targets.at(i)))
			++failures;
	}
	if (failures > 0)
		lm::warning(this, tr("LibreMerge"),
			tr("%n item(s) could not be copied.", nullptr, failures));
	refreshRenameMoveRows();
	updateActions();
}

void FolderCompareView::deleteSelected(const QList<int> &sides)
{
	QList<QTreeWidgetItem *> rows;
	for (QTreeWidgetItem *row : m_tree->selectedItems())
	{
		bool any = false;
		for (const int side : sides)
			any = any || !sidePath(row, side).isEmpty();
		if (any)
			rows.append(row);
	}
	if (rows.isEmpty())
		return;

	if (lm::question(this, tr("LibreMerge"), lm::useRecycleBin()
			? tr("Move %n item(s) to the Trash?", nullptr, rows.size())
			: tr("Permanently delete %n item(s)?", nullptr, rows.size())) != QMessageBox::Yes)
		return;

	deleteRows(rows, sides);
}

void FolderCompareView::deleteRows(const QList<QTreeWidgetItem *> &rows,
	const QList<int> &sides)
{
	// to the Trash (FOF_ALLOWUNDO), or gone, as Options > System says
	const bool trash = lm::useRecycleBin();
	int failures = 0;
	for (QTreeWidgetItem *row : rows)
	{
		bool ok = true;
		for (const int side : sides)
		{
			const QString path = sidePath(row, side);
			if (path.isEmpty())
				continue;
			const bool gone = trash ? lm::moveToTrash(path)
				: QFileInfo(path).isDir() ? QDir(path).removeRecursively() : QFile::remove(path);
			if (!gone)
				ok = false;
		}
		if (!ok)
			++failures;
		updateRowFromDisk(row);
	}
	if (failures > 0)
		lm::warning(this, tr("LibreMerge"), trash
			? tr("%n item(s) could not be moved to the Trash.", nullptr, failures)
			: tr("%n item(s) could not be deleted.", nullptr, failures));
	refreshRenameMoveRows();
	updateActions();
}

void FolderCompareView::itemActivated(QTreeWidgetItem *item, int column)
{
	Q_UNUSED(column);
	if (item == nullptr)
		return;
	if (item->data(0, RoleParentFolder).toBool())
	{
		openParentFolders();
		return;
	}
	// CDirView::OnChar: Enter opens the selection, two or three items
	// compared with each other (nothing when they do not go together)
	const QList<QTreeWidgetItem *> rows = selectedResultRows();
	if (rows.size() >= 2 && rows.contains(item))
	{
		if (itemsComparable(SelectionNormal))
			openSelection(SelectionNormal);
		return;
	}
	openRow(item);
}

void FolderCompareView::openRow(QTreeWidgetItem *row)
{
	if (row == nullptr)
		return;
	if (!row->data(0, RoleIsFile).toBool())
	{
		// a folder item of a comparison without its subfolders
		if (!m_recursive && row->data(0, RoleCategory).isValid())
			openFolderRow(row);
		return;
	}
	// upstream's CDirView::Open: every side opens, one the item misses as
	// an empty untitled pane (its path left empty)
	QStringList paths;
	for (int i = 0; i < m_sides; ++i)
		paths.append(sidePath(row, i));
	if (m_sides == 3)
		emit openFileComparison3Requested(paths);
	else
		emit openFileComparisonRequested(paths.at(0), paths.at(1));
}

QStringList FolderCompareView::roots() const
{
	QStringList dirs;
	for (int i = 0; i < m_sides; ++i)
		dirs.append(m_roots[i]);
	return dirs;
}

FolderCompareView::Upward FolderCompareView::upwardDirectory(QStringList *parents) const
{
	parents->clear();
	// an archive's folders (CTempPathContext), at their root as the left
	// side's path says: no folder above them to go up to, as an archive
	// opened from a folder comparison opens in a tab of its own here.
	// None at all when the global filter leaves the archives themselves
	// out. Upstream also goes up from the root of the "original" and
	// "altered" halves of one archive (its Zip > Both), which LibreMerge
	// does not compare
	if (!m_archiveRoots.isEmpty() && m_archiveSources.size() == m_sides
		&& QDir::cleanPath(m_roots[0]).length()
			<= QDir::cleanPath(m_archiveRoots.at(0)).length())
	{
		// through IDiffFilter, as upstream holds it (m_piFilterGlobal)
		const IDiffFilter *filter = lm::globalFileFilter();
		const auto source = [this](int side) {
			return m_archiveSources.at(side).toStdString();
		};
		const bool included = filter == nullptr || (m_sides < 3
			? filter->includeFile(source(0), source(1))
			: filter->includeFile(source(0), source(1), source(2)));
		return included ? Upward::No : Upward::Never;
	}
	// the folders the compared ones are in, when every side has one
	for (int i = 0; i < m_sides; ++i)
	{
		const QString root = QDir::cleanPath(m_roots[i]);
		const QString parent = QFileInfo(root).path();
		if (parent == root || !QFileInfo(parent).isDir())
		{
			parents->clear();
			return Upward::Never;
		}
		parents->append(parent);
	}
	return Upward::Regular;
}

void FolderCompareView::openParentFolders()
{
	// a disabled ".." goes nowhere (OpenParentDirectory)
	QStringList parents;
	if (upwardDirectory(&parents) != Upward::Regular)
		return;
	// in the App Sandbox, folders above the ones given are asked for
	if (!lm::ensureAccess(this, parents))
		return;
	if (QGuiApplication::keyboardModifiers() & Qt::ControlModifier)
		emit openFolderComparisonRequested(parents);
	else
		compareInPlace(parents);
}

void FolderCompareView::openFolderRow(QTreeWidgetItem *row)
{
	QStringList dirs;
	for (int i = 0; i < m_sides; ++i)
	{
		const QString path = intendedSidePath(row, i);
		if (!QFileInfo(path).isDir() && lm::askCreatePairFolder(this, path))
			QDir().mkpath(path);
		if (!QFileInfo(path).isDir())
			return;
		dirs.append(path);
	}
	if (QGuiApplication::keyboardModifiers() & Qt::ControlModifier)
		emit openFolderComparisonRequested(dirs);
	else
		compareInPlace(dirs);
}

void FolderCompareView::compareInPlace(const QStringList &dirs)
{
	if (m_job)
		return; // still comparing
	// other folders are another comparison, with its own context and no
	// hidden items yet (CDirDoc::InitCompare); a recompare keeps them
	m_hiddenItems.clear();
	m_hiddenSet.clear();
	start(dirs);
	emit rootsChanged();
}

QList<QTreeWidgetItem *> FolderCompareView::selectedResultRows() const
{
	QList<QTreeWidgetItem *> rows;
	for (QTreeWidgetItemIterator it(m_tree, QTreeWidgetItemIterator::Selected);
		*it != nullptr; ++it)
		if ((*it)->data(0, RoleCategory).isValid()) // not a node made for the tree
			rows.append(*it);
	return rows;
}

bool FolderCompareView::itemsComparable(SelectionType type) const
{
	const QList<QTreeWidgetItem *> rows = selectedResultRows();
	if (rows.isEmpty() || rows.size() > 3)
		return false;
	// a comparison with its subfolders compares no folder as an item, as
	// upstream's menu leaves Compare out when one is selected; one without
	// them opens a folder item by itself (AreItemsComparableIndivisually)
	for (QTreeWidgetItem *row : rows)
		if (!row->data(0, RoleIsFile).toBool())
			return !m_recursive && rows.size() == 1 && type == SelectionNormal;
	const auto exists = [this](QTreeWidgetItem *row, int side) {
		return !sidePath(row, side).isEmpty();
	};
	// upstream's paths compare without case
	bool sameFolder = true;
	for (int side = 1; side < m_sides; ++side)
		sameFolder = sameFolder
			&& QString::compare(m_roots[0], m_roots[side], Qt::CaseInsensitive) == 0;
	if (rows.size() == 1)
		return type == SelectionNormal;
	if (rows.size() == 2)
	{
		// AreItemsOpenable for two items, of a two-way comparison
		if (m_sides != 2)
			return false;
		const bool left1 = exists(rows[0], 0), right1 = exists(rows[0], 1);
		const bool left2 = exists(rows[1], 0), right2 = exists(rows[1], 1);
		switch (type)
		{
		case SelectionNormal:
		{
			// on different sides, or one on a side and one on both
			const bool firstOnly1 = left1 && !right1, secondOnly1 = !left1 && right1;
			const bool firstOnly2 = left2 && !right2, secondOnly2 = !left2 && right2;
			const bool both1 = left1 && right1, both2 = left2 && right2;
			if ((firstOnly1 && (secondOnly2 || both2)) || (secondOnly1 && (firstOnly2 || both2))
				|| (both1 && (firstOnly2 || secondOnly2)))
				return true;
			break;
		}
		case SelectionLeft1Left2:
			if (left1 && left2)
				return true;
			break;
		case SelectionRight1Right2:
			if (right1 && right2)
				return true;
			break;
		case SelectionLeft1Right2:
			if (left1 && right2)
				return true;
			break;
		case SelectionLeft2Right1:
			if (right1 && left2)
				return true;
			break;
		}
		return sameFolder;
	}
	// three items, one on each side, of a three-way comparison
	if (m_sides != 3 || type != SelectionNormal)
		return false;
	bool taken[3] = {};
	for (QTreeWidgetItem *row : rows)
	{
		int only = -1;
		for (int side = 0; side < 3; ++side)
			if (exists(row, side))
				only = only == -1 ? side : -2;
		if (only < 0 || taken[only])
			return sameFolder;
		taken[only] = true;
	}
	return true;
}

bool FolderCompareView::itemsComparableIndividually() const
{
	const QList<QTreeWidgetItem *> rows = selectedResultRows();
	if (rows.isEmpty())
		return false;
	for (QTreeWidgetItem *row : rows)
		if (!row->data(0, RoleIsFile).toBool())
			return false;
	return true;
}

void FolderCompareView::openSelection(SelectionType type)
{
	if (!itemsComparable(type))
		return;
	const QList<QTreeWidgetItem *> rows = selectedResultRows();
	if (rows.size() == 1)
	{
		openRow(rows.first());
		return;
	}
	const auto exists = [this](QTreeWidgetItem *row, int side) {
		return !sidePath(row, side).isEmpty();
	};
	if (rows.size() == 2)
	{
		// GetOpenTwoItems: the first item on the left, a side of each
		QTreeWidgetItem *first = rows[0];
		QTreeWidgetItem *second = rows[1];
		int panes[2] = { 0, 1 };
		switch (type)
		{
		case SelectionNormal:
			if ((!exists(first, 0) && exists(first, 1))
				|| (exists(first, 0) && exists(first, 1) && exists(second, 0)
					&& !exists(second, 1)))
				std::swap(first, second);
			break;
		case SelectionLeft1Left2:
			panes[1] = 0;
			break;
		case SelectionRight1Right2:
			panes[0] = 1;
			break;
		case SelectionLeft1Right2:
			break;
		case SelectionLeft2Right1:
			std::swap(first, second);
			break;
		}
		emit openFileComparisonRequested(intendedSidePath(first, panes[0]),
			intendedSidePath(second, panes[1]));
		return;
	}
	// GetOpenThreeItems: each item on the side it is on
	QTreeWidgetItem *bySide[3] = {};
	for (QTreeWidgetItem *row : rows)
		for (int side = 0; side < 3; ++side)
			if (exists(row, side) && bySide[side] == nullptr)
			{
				bySide[side] = row;
				break;
			}
	QStringList paths;
	for (int side = 0; side < 3; ++side)
		paths.append(intendedSidePath(bySide[side] != nullptr ? bySide[side] : rows[side], side));
	emit openFileComparison3Requested(paths);
}

/** OnMergeCompareWithRenamedMoved: for each selected item, every pairing
    of the items its set has on each side, each opened; a side with none
    is an empty pane, and is left out for folders. */
void FolderCompareView::compareWithRenamedMoved()
{
	QList<QStringList> openings;
	QList<bool> folders;
	for (QTreeWidgetItem *row : selectedResultRows())
	{
		const lm::FolderCompareItem *item = resultItem(row);
		if (item == nullptr)
			continue;
		QList<QStringList> sides = lm::renamedMovedSidePaths(m_result, *item);
		if (sides.size() != m_sides)
			continue;
		for (QStringList &paths : sides)
			if (paths.isEmpty())
				paths.append(QString()); // GetEmptyItem
		const bool isDir = item->isDir;
		const auto add = [&openings, &folders, isDir](QStringList chosen) {
			if (isDir)
				chosen.removeAll(QString());
			openings.append(chosen);
			folders.append(isDir);
		};
		for (const QString &first : sides.at(0))
			for (const QString &second : sides.at(1))
			{
				if (m_sides == 2)
					add({ first, second });
				else
					for (const QString &third : sides.at(2))
						add({ first, second, third });
			}
	}
	for (int i = 0; i < openings.size(); ++i)
	{
		const QStringList &paths = openings.at(i);
		if (folders.at(i))
			emit openFolderComparisonRequested(paths);
		else if (paths.size() == 3)
			emit openFileComparison3Requested(paths);
		else
			emit openFileComparisonRequested(paths.at(0), paths.at(1));
	}
}

/** The rows of the sets of renamed and moved items say again what is in
    their sets, as a copy or a delete changes them (upstream's list draws
    them anew). */
void FolderCompareView::refreshRenameMoveRows()
{
	if (!m_result.context || !m_result.context->m_pRenameMoveDetection)
		return;
	for (QTreeWidgetItemIterator it(m_tree); *it != nullptr; ++it)
	{
		QTreeWidgetItem *row = *it;
		const lm::FolderCompareItem *item = resultItem(row);
		const QVariant group = row->data(0, RoleRenameMoveGroup);
		if (item == nullptr || ((!group.isValid() || group.toInt() == -1)
				&& lm::renameMoveGroup(*item) == -1))
			continue;
		setRowCategory(row,
			static_cast<lm::FolderCompareItem::Category>(row->data(0, RoleCategory).toInt()),
			static_cast<lm::FolderCompareItem::ThreeWayInfo>(row->data(0, RoleThreeWay).toInt()),
			!row->data(0, RoleIsFile).toBool());
	}
}

void FolderCompareView::compareSelection()
{
	if (itemsComparable(SelectionNormal))
		openSelection(SelectionNormal);
	else if (itemsComparableIndividually())
		for (QTreeWidgetItem *row : selectedResultRows())
			openRow(row);
}

void FolderCompareView::selectRowsForTest(const QStringList &names)
{
	m_tree->clearSelection();
	for (const QString &name : names)
		if (QTreeWidgetItem *row = findRowByName(name))
			row->setSelected(true);
}

// --- WinMerge's Tools > Generate Patch from the list ---

namespace
{

/** DirActions::IsItemIdenticalOrSkipped: a file identical, skipped or in
    error; a folder when one in it is. */
bool identicalOrSkipped(const DIFFITEM &di)
{
	if (!di.HasChildren())
		return di.diffcode.diffcode != 0 && (di.diffcode.isResultSame()
			|| di.diffcode.isResultFiltered() || di.diffcode.isResultError());
	for (DIFFITEM *child = di.GetFirstChild(); child != nullptr; child = child->GetFwdSiblingLink())
		if (identicalOrSkipped(*child))
			return true;
	return false;
}

/** IsItemNavigableDiff: an item with differences, one on some side only
    among them. */
bool navigableDiff(const DIFFITEM &di)
{
	if (di.diffcode.diffcode == 0)
		return false;
	if (di.diffcode.isResultFiltered() || di.diffcode.isResultError())
		return false;
	if (!di.diffcode.isResultDiff() && di.diffcode.existAll())
		return false;
	return true;
}

} // namespace

bool FolderCompareView::selectionHasIdenticalOrSkipped() const
{
	for (QTreeWidgetItem *row : selectedResultRows())
	{
		const lm::FolderCompareItem *item = resultItem(row);
		if (item != nullptr && item->engineItem != nullptr && identicalOrSkipped(*item->engineItem))
			return true;
	}
	return false;
}

QList<lm::PatchFiles> FolderCompareView::patchItems(bool diffsOnly) const
{
	QList<lm::PatchFiles> items;
	const CDiffContext *context = m_result.context.get();
	if (context == nullptr)
		return items;
	// each engine item's place in the result, for its image
	QHash<const DIFFITEM *, int> places;
	for (int i = 0; i < m_result.items.size(); ++i)
		if (m_result.items.at(i).engineItem != nullptr)
			places.insert(m_result.items.at(i).engineItem, i);

	// AddPatchItem: a folder by the items in it, the first two sides only
	std::function<void(const DIFFITEM &)> add = [&](const DIFFITEM &di) {
		if (di.diffcode.diffcode == 0)
			return;
		if (di.diffcode.isDirectory())
		{
			for (DIFFITEM *child = di.GetFirstChild(); child != nullptr; child = child->GetFwdSiblingLink())
				add(*child);
			return;
		}
		if (diffsOnly && !navigableDiff(di))
			return;
		if (!di.diffcode.exists(0) && !di.diffcode.exists(1))
			return;
		lm::PatchFiles files;
		for (int side = 0; side < 2; ++side)
		{
			if (!di.diffcode.exists(side))
				continue;
			const String &name = di.diffFileInfo[side].filename.get();
			const String &subdir = di.diffFileInfo[side].path.get();
			const QString patchName = QString::fromStdString(
				subdir.empty() ? name : paths::ConcatPath(subdir, name));
			const QString file = QString::fromStdString(paths::ConcatPath(
				di.getFilepath(side, context->GetNormalizedPath(side)), name));
			(side == 0 ? files.pathLeft : files.pathRight) = patchName;
			(side == 0 ? files.lfile : files.rfile) = file;
		}
		files.title = !files.pathLeft.isEmpty() ? files.pathLeft : files.pathRight;
		const auto place = places.constFind(&di);
		if (place != places.constEnd())
		{
			const lm::FolderCompareItem &item = m_result.items.at(*place);
			files.diffStatus = static_cast<int>(categoryImage(item.category, item.fileType, item.isDir));
		}
		items.append(files);
	};
	for (QTreeWidgetItem *row : selectedResultRows())
	{
		const lm::FolderCompareItem *item = resultItem(row);
		if (item != nullptr && item->engineItem != nullptr && !item->removed)
			add(*item->engineItem);
	}
	return items;
}

void FolderCompareView::generatePatch()
{
	// PromptPatchOnlyDiffItems: asked only when some selected item would
	// be left out
	bool diffsOnly = true;
	if (selectionHasIdenticalOrSkipped())
	{
		const std::optional<bool> answer = lm::askOnlyDiffItems(this);
		if (!answer.has_value())
			return;
		diffsOnly = *answer;
	}
	lm::createPatch(this, patchItems(diffsOnly));
}

// --- WinMerge's Tools > Generate Report ---

namespace
{

/** The text of a tree's header for a column. */
QString headerText(const QTreeWidget *tree, int column)
{
	return tree->headerItem()->text(column);
}

} // namespace

lm::FolderReportData FolderCompareView::reportData(QList<QTreeWidgetItem *> *items) const
{
	lm::FolderReportData data;
	// SetRootPaths: the folders, an archive's by its own path
	// (ApplyDisplayRoot)
	for (int side = 0; side < m_sides; ++side)
	{
		QString root = QDir::cleanPath(m_roots[side]);
		if (side < m_archiveRoots.size() && side < m_archiveSources.size())
		{
			const QString temp = QDir::cleanPath(m_archiveRoots.at(side));
			if (root == temp || root.startsWith(temp + QLatin1Char('/')))
				root = m_archiveSources.at(side) + root.mid(temp.size());
		}
		data.roots.append(QDir::toNativeSeparators(root));
	}
	// the columns shown, in their order on screen
	QList<int> columns;
	const QHeaderView *header = m_tree->header();
	for (int visual = 0; visual < header->count(); ++visual)
	{
		const int logical = header->logicalIndex(visual);
		if (header->isSectionHidden(logical))
			continue;
		columns.append(logical);
		data.columns.append({ headerText(m_tree, logical),
			QStringLiteral("WDirHdr_") + columnRegistryName(logical) });
	}
	// the rows listed, in their order: what the View filters and the
	// hidden items leave, a collapsed folder's without its items; each in
	// the list's colors (its own when the comparison colors none, where
	// upstream wrote black on black)
	const QPalette palette = m_tree->palette();
	std::function<void(QTreeWidgetItem *, int)> add = [&](QTreeWidgetItem *item, int level) {
		if (item->isHidden())
			return;
		lm::FolderReportData::Row row;
		for (const int col : columns)
			row.cells.append(item->text(col));
		const QBrush background = item->background(0);
		const QBrush text = item->foreground(0);
		row.background = background.style() != Qt::NoBrush
			? background.color() : palette.color(QPalette::Base);
		row.text = text.style() != Qt::NoBrush ? text.color() : palette.color(QPalette::Text);
		row.image = item->data(0, RoleImage).isValid() ? item->data(0, RoleImage).toInt() : -1;
		row.indent = level;
		row.parentFolder = item->data(0, RoleParentFolder).toBool();
		data.rows.append(row);
		if (items != nullptr)
			items->append(item);
		if (item->isExpanded())
			for (int i = 0; i < item->childCount(); ++i)
				add(item->child(i), level + 1);
	};
	for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
		add(m_tree->topLevelItem(i), 0);
	return data;
}

bool FolderCompareView::writeReport(const lm::ReportSettings &settings, bool fromCommandLine)
{
	QList<QTreeWidgetItem *> items;
	lm::FolderReportData data = reportData(&items);
	const bool html = settings.type == lm::ReportType::SimpleHtml;
	QString path = settings.file;
	// the clipboard alone: a temporary file of the style's extension
	std::unique_ptr<TempFile> temp;
	if (path.isEmpty())
	{
		temp = std::make_unique<TempFile>();
		path = QString::fromStdString(temp->Create(String(),
			lm::reportExtension(settings.type).toStdString()));
	}
	else if (!fromCommandLine)
	{
		lm::ensureWriteAccess(this, path, tr(
			"To write the report, LibreMerge needs your permission "
			"to write in this folder:\n%1\n\n"
			"Click Allow to give it, or pick a folder above it."));
	}
	if (html && settings.includeFileReport)
		writeFileReports(path, items, &data);
	QString error;
	bool ok = lm::writeFolderReport(data, settings.type, path, &error);
	if (ok && settings.copyToClipboard && !lm::copyReportToClipboard(path, html))
	{
		ok = false;
		error = tr("Failed to copy to clipboard.");
	}
	m_reportTempFile = std::move(temp);
	if (!ok)
	{
		// upstream shows none of its errors
		lm::showError(this, tr("Error creating the report:\n%1").arg(error));
		return false;
	}
	// -or: no message, and nothing opened (CDirDoc's GetReportFile check)
	if (fromCommandLine)
		return true;
	lm::showInformation(this, tr("Report created successfully."));
	if (settings.openReport)
	{
		if (html)
			QDesktopServices::openUrl(QUrl::fromLocalFile(path));
		else
			lm::openInExternalEditor(this, path, 1);
	}
	return true;
}

void FolderCompareView::writeFileReports(const QString &path,
	const QList<QTreeWidgetItem *> &items, lm::FolderReportData *data)
{
	// DirCmpReport: "<report>.files" next to the report, made before the
	// rows even if none gets a report
	const QFileInfo info(path);
	const QString name = info.fileName();
	const int dot = name.lastIndexOf(QLatin1Char('.'));
	data->linkFolder = (dot >= 0 ? name.left(dot) : name) + QStringLiteral(".files");
	const QString destination = info.path() + QLatin1Char('/') + data->linkFolder;
	QDir().mkpath(destination);
	const lm::FileReportOptions options = lm::fileReportOptions();
	for (int i = 0; i < data->rows.size() && i < items.size(); ++i)
	{
		// FileCmpReport: the files that differ or that a side misses
		// (IsItemNavigableDiff), not an archive
		QTreeWidgetItem *item = items.at(i);
		if (data->rows.at(i).parentFolder || !item->data(0, RoleIsFile).toBool())
			continue;
		using Cat = lm::FolderCompareItem::Category;
		const auto category = static_cast<Cat>(item->data(0, RoleCategory).toInt());
		if (category == Cat::Identical || category == Cat::Skipped || category == Cat::Error
			|| category == Cat::NotCompared || category == Cat::Aborted)
			continue;
		QStringList paths;
		QString existing;
		for (int side = 0; side < m_sides; ++side)
		{
			paths.append(sidePath(item, side));
			if (existing.isEmpty())
				existing = paths.back();
		}
		if (lm::isArchiveFile(intendedSidePath(item, 0)) || existing.isEmpty())
			continue;
		// "<row>_<the item's path, its slashes as underscores>.html"
		const QString folder = item->data(0, RoleFolder).toString();
		QString relative = QFileInfo(existing).fileName();
		if (!folder.isEmpty())
			relative = folder + QLatin1Char('/') + relative;
		relative.replace(QLatin1Char('/'), QLatin1Char('_'));
		const QString link = QString::number(i) + QLatin1Char('_') + relative + QStringLiteral(".html");
		// opened out of sight (upstream opens each in a window and closes
		// it); its errors only on the terminal, as upstream's go to the log
		QString error;
		std::unique_ptr<QWidget> view = lm::openReportComparison(paths, &error);
		if (view == nullptr || !lm::writeFileReport({ view.get() },
				destination + QLatin1Char('/') + link, options, &error))
		{
			if (!error.isEmpty())
				fprintf(stderr, "%s\n", qPrintable(error));
			continue;
		}
		(*data).rows[i].link = link;
	}
}

void FolderCompareView::generateReport()
{
	// upstream's item stays on while a comparison runs, and its report
	// then waits for nothing and is lost
	if (isComparing())
		return;
	FolderReportDialog dialog(this);
	if (!lm::runReportDialog(dialog))
		return;
	writeReport(dialog.settings(), false);
}
