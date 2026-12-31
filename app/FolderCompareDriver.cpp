// SPDX-License-Identifier: GPL-3.0-or-later
// Driver over the engine's folder compare: DirScan_GetItems collects the
// item tree into CDiffContext, DirScan_CompareItems runs the content
// compare. Upstream drives the same functions from CDiffThread; here the
// caller supplies the thread (FolderCompareView runs it via QtConcurrent)
// and polls progress through FolderCompareJob.
#include "pch.h"

#include "FolderCompareDriver.h"
#include "EngineOptions.h"
#include "FileFilters.h"
#include "ImageFormats.h"

#include <climits>
#include <set>
#include <QCoreApplication>
#include <QHash>
#include <QSettings>
#include <Poco/Semaphore.h>

#include "CompareStats.h"
#include "DiffContext.h"
#include "DiffItem.h"
#include "DiffThread.h"
#include "DiffWrapper.h"
#include "DirScan.h"
#include "FileFilterHelper.h"
#include "FilterEngine/FilterExpression.h"
#include "OptionsDef.h"
#include "OptionsMgr.h"
#include "IAbortable.h"
#include "PathContext.h"
#include "PropertySystem.h"
#include "RenameMoveDetection.h"
#include "Logger.h"
#include "paths.h"
#include "unicoder.h"

namespace lm
{

namespace
{

QString sideString(const String &s)
{
	return QString::fromUtf8(s.data(), static_cast<int>(s.size()));
}

/** WinMerge's ColStatusGet decision ladder; the order matters (an error
    or an abort first, skipped before unique, unique before the
    missing-on-one-side cases). */
FolderCompareItem::Category classify(const DIFFITEM &di, int sides)
{
	if (di.diffcode.isResultError())
		return FolderCompareItem::Error;
	if (di.diffcode.isResultAbort())
		return FolderCompareItem::Aborted;
	if (di.diffcode.isResultFiltered())
		return FolderCompareItem::Skipped;
	if (di.diffcode.isSideFirstOnly())
		return FolderCompareItem::LeftOnly;
	if (di.diffcode.isSideSecondOnly())
		return sides < 3 ? FolderCompareItem::RightOnly
		                 : FolderCompareItem::MiddleOnly;
	if (di.diffcode.isSideThirdOnly())
		return FolderCompareItem::RightOnly;
	if (sides > 2 && !di.diffcode.existsFirst())
		return FolderCompareItem::MissingLeft;
	if (sides > 2 && !di.diffcode.existsSecond())
		return FolderCompareItem::MissingMiddle;
	if (sides > 2 && !di.diffcode.existsThird())
		return FolderCompareItem::MissingRight;
	if (di.diffcode.isResultSame())
		return FolderCompareItem::Identical;
	if (di.diffcode.isResultDiff())
		return FolderCompareItem::Different;
	// no result: a folder of a comparison without its subfolders, which
	// compares no folder (ColStatusGet says nothing of it)
	return FolderCompareItem::NotCompared;
}

/** Which pair stayed identical (the 3-way suffix of WinMerge's Result
    column). */
FolderCompareItem::ThreeWayInfo threeWayInfo(const DIFFITEM &di)
{
	switch (di.diffcode.diffcode & DIFFCODE::COMPAREFLAGS3WAY)
	{
	case DIFFCODE::DIFF1STONLY: return FolderCompareItem::MiddleRightIdentical;
	case DIFFCODE::DIFF2NDONLY: return FolderCompareItem::LeftRightIdentical;
	case DIFFCODE::DIFF3RDONLY: return FolderCompareItem::LeftMiddleIdentical;
	}
	return FolderCompareItem::NoInfo;
}

class JobAbortable : public IAbortable
{
public:
	explicit JobAbortable(const FolderCompareJob *job) : m_job(job) {}
	bool ShouldAbort() const override
	{
		return m_job != nullptr && m_job->abortRequested();
	}
private:
	const FolderCompareJob *m_job;
};

} // namespace

FolderCompareItem::Category classifyForTest(unsigned diffcode, int sides)
{
	DIFFITEM di;
	di.diffcode.diffcode = diffcode;
	return classify(di, sides);
}

FolderCompareJob::FolderCompareJob(int sides)
	: m_stats(new CompareStats(sides))
{
	m_stats->SetCompareThreadCount(1);
}

FolderCompareJob::~FolderCompareJob() = default;

int FolderCompareJob::comparedItems() const
{
	return m_stats->GetComparedItems();
}

int FolderCompareJob::totalItems() const
{
	return m_stats->GetTotalItems();
}

FolderCompareResult compareFolders(const QString &leftDir, const QString &rightDir,
	bool recursive, const std::shared_ptr<FolderCompareJob> &jobIn,
	const QString &filterMask)
{
	return compareFolders(QStringList{ leftDir, rightDir }, recursive,
		jobIn, filterMask);
}

FolderCompareResult compareFolders(const QStringList &dirs,
	bool recursive, const std::shared_ptr<FolderCompareJob> &jobIn,
	const QString &filterMask, int compareMethod)
{
	// a filter of its own for the mask: no preset files to name
	auto filter = std::make_shared<FileFilterHelper>();
	const QString mask = filterMask.trimmed().isEmpty()
		? QStringLiteral("*.*") : filterMask.trimmed();
	filter->SetMaskOrExpression(mask.toStdString());
	return compareFolders(dirs, recursive, jobIn, filter, compareMethod);
}

FolderCompareResult compareFolders(const QStringList &dirs,
	bool recursive, const std::shared_ptr<FolderCompareJob> &jobIn,
	const std::shared_ptr<FileFilterHelper> &filterIn, int compareMethod)
{
	const int sides = dirs.size();
	const int method = compareMethod >= 0 ? compareMethod : currentCompareMethod();
	FolderCompareResult result;
	result.sides = sides;
	std::shared_ptr<FolderCompareJob> job = jobIn;
	if (!job)
		job = std::make_shared<FolderCompareJob>(sides);

	PathContext paths;
	paths.SetSize(sides);
	for (int i = 0; i < sides; ++i)
		paths.SetPath(i, dirs.at(i).toStdString(), false);
	// the context outlives this call, in the result: the display filter
	// asks about its items later
	const auto context = std::make_shared<CDiffContext>(paths, method);
	CDiffContext &ctxt = *context;

	ctxt.m_pCompareStats = job->stats();
	ctxt.m_bRecursive = recursive;

	JobAbortable abortable(job.get());
	ctxt.SetAbortable(&abortable);

	// false for Binary Contents, which takes no options: WinMerge's
	// InitDiffContext ignores the result as well
	ctxt.CreateCompareOptions(method, currentDiffOptions());

	// WinMerge's InitDiffContext, with Options > Compare > Folder: Full
	// Contents diffs files up to the quick limit (4 MB by default) as
	// text, compares up to the binary one (64 MB) with Quick Contents and only larger
	// files byte by byte; left at 0, every file went byte by byte,
	// ignoring the whitespace/case/EOL options and the line filters
	COptionsMgr *mgr = GetOptionsMgr();
	ctxt.m_bIgnoreSmallTimeDiff = mgr->GetBool(OPT_IGNORE_SMALL_FILETIME);
	ctxt.m_bStopAfterFirstDiff = mgr->GetBool(OPT_CMP_STOP_AFTER_FIRST);
	ctxt.m_nQuickCompareLimit = mgr->GetInt(OPT_CMP_QUICK_LIMIT);
	ctxt.m_nBinaryCompareLimit = mgr->GetInt(OPT_CMP_BINARY_LIMIT);
	ctxt.m_bWalkUniques = mgr->GetBool(OPT_CMP_WALK_UNIQUE_DIRS);
	ctxt.m_bIgnoreReparsePoints = mgr->GetBool(OPT_CMP_IGNORE_REPARSE_POINTS);
	// how the files' encodings are guessed (Options > Codepage)
	ctxt.m_iGuessEncodingType = codepageDetection();
	// off, the same text in another encoding is a difference
	ctxt.m_bIgnoreCodepage = ignoreCodepageDifferences();
	ctxt.m_pFilterList = currentLineFilters();
	ctxt.m_pSubstitutionList = currentSubstitutionFilters();

	// the file filter, with the comparison to evaluate its expressions in
	// (CDirDoc::InitDiffContext)
	std::shared_ptr<FileFilterHelper> filter = filterIn;
	if (!filter)
	{
		filter = std::make_shared<FileFilterHelper>();
		filter->SetMaskOrExpression(_T("*.*"));
	}
	ctxt.m_piFilterGlobal = filter.get();
	ctxt.m_piFilterGlobal->SetDiffContext(&ctxt);

	// the additional comparison conditions: items found identical are
	// different when the expression does not hold for them
	const String additionalCompareCondition = mgr->GetString(OPT_CMP_ADDITIONAL_CONDITION);
	if (!additionalCompareCondition.empty())
	{
		ctxt.m_pAdditionalCompareExpression = std::make_unique<FilterExpression>(
			ucr::toUTF8(additionalCompareCondition));
		ctxt.m_pAdditionalCompareExpression->SetDiffContext(&ctxt);
		const FilterExpression &expression = *ctxt.m_pAdditionalCompareExpression;
		result.additionalCondition = QString::fromStdString(
			expression.name.empty() ? expression.expression : expression.name);
	}

	// the renamed and moved items: looked for by the keys' expression once
	// the items are collected
	const int renameMoveDetection = mgr->GetInt(OPT_CMP_RENAME_MOVE_DETECTION);
	if (renameMoveDetection > 0)
	{
		const String renameMoveKeyExpression = mgr->GetString(OPT_CMP_RENAME_MOVE_KEY);
		if (!renameMoveKeyExpression.empty())
		{
			ctxt.m_pRenameMoveDetection = std::make_unique<RenameMoveDetection>();
			FilterExpression renameMoveKeyExpressionObj(ucr::toUTF8(renameMoveKeyExpression));
			renameMoveKeyExpressionObj.SetDiffContext(&ctxt);
			ctxt.m_pRenameMoveDetection->SetRenameMoveKeyExpression(&renameMoveKeyExpressionObj);
		}
	}

	// the properties the expressions read with prop() (the hash ones):
	// DirScan reads them for every file it does not filter out
	std::set<String> nameSet;
	for (const auto &name : filter->GetPropertyNames())
		nameSet.insert(name);
	if (ctxt.m_pAdditionalCompareExpression)
		for (const auto &name : ctxt.m_pAdditionalCompareExpression->GetPropertyNames())
			nameSet.insert(ucr::toTString(name));
	if (ctxt.m_pRenameMoveDetection)
		for (const auto &name : ctxt.m_pRenameMoveDetection->GetRenameMoveKeyExpression()->GetPropertyNames())
			nameSet.insert(ucr::toTString(name));
	const std::vector<String> names(nameSet.begin(), nameSet.end());
	ctxt.m_pPropertySystem.reset(new PropertySystem(names));

	// CheckFilter: an expression that does not parse is left out, its
	// error on the log
	if (ctxt.m_pAdditionalCompareExpression && ctxt.m_pAdditionalCompareExpression->errorCode != 0)
	{
		RootLogger::Error(formatFilterError(*ctxt.m_pAdditionalCompareExpression).toStdString());
		ctxt.m_pAdditionalCompareExpression.reset();
		result.additionalCondition.clear();
	}
	if (ctxt.m_pRenameMoveDetection)
	{
		FilterExpression *key = ctxt.m_pRenameMoveDetection->GetRenameMoveKeyExpression();
		if (key && key->errorCode != 0)
		{
			RootLogger::Error(formatFilterError(*key).toStdString());
			ctxt.m_pRenameMoveDetection->SetRenameMoveKeyExpression(nullptr);
		}
	}

	// image compare in folder compare (WinMerge option, off by default):
	// matching pairs compare by pixels through the registered hook, with
	// the same color-distance threshold as the image window
	FileFilterHelper imgFilter;
	if (lm::imageCompareInFolderCompare())
	{
		ctxt.m_bEnableImageCompare = true;
		ctxt.m_dColorDistanceThreshold = QSettings().value(
			QStringLiteral("ImageCompare/ColorDistanceThreshold"), 0).toInt()
			/ 1000.0;
		imgFilter.SetMaskOrExpression(
			lm::imageFilePatterns().toStdString());
		ctxt.m_pImgfileFilter = &imgFilter;
	}

	ctxt.InitDiffItemList();

	Poco::Semaphore semaphore(0, INT_MAX);
	DiffFuncStruct myStruct;
	myStruct.context = &ctxt;
	myStruct.pSemaphore = &semaphore;
	// CDiffThread::SetThreadCount: the content compares share the CPU
	// cores the options give them (DirScan_CompareItems counts them)
	myStruct.nThreadCount = mgr->GetInt(OPT_CMP_COMPARE_THREADS);
	// DirScan_GetItems only releases the per-item semaphore when a collect
	// callback is installed (it is always set in upstream's CDiffThread)
	myStruct.m_fncCollect = [](DiffFuncStruct *) {};

	const String subdirs[3] = {};
	DirScan_GetItems(paths, subdirs, &myStruct, false /*casesensitive*/,
		recursive ? -1 : 0, nullptr, ctxt.m_bWalkUniques);
	// the collect function's end: the renamed (and moved) items matched,
	// then merged into one row each as Options say; the contents are
	// compared after, the merged items as one
	if (ctxt.m_pRenameMoveDetection)
	{
		ctxt.m_pRenameMoveDetection->Detect(ctxt, renameMoveDetection > 1);
		const int nRenameMoveMergeMode = mgr->GetInt(OPT_CMP_RENAME_MOVE_MERGE_MODE);
		if (nRenameMoveMergeMode > 0)
			ctxt.m_pRenameMoveDetection->Merge(ctxt, nRenameMoveMergeMode > 1);
		result.mergedMovedItems = ctxt.m_pRenameMoveDetection->HasMergedMovedItems();
	}
	// upstream's collect thread releases the semaphore once more to signal
	// that the collect phase is complete (see DiffThreadCollect)
	semaphore.set();
	DirScan_CompareItems(&myStruct, nullptr);

	// the list goes folder first, then what is in it: a folder's place is
	// known by the time its items come
	QHash<const DIFFITEM *, int> placeOf;
	DIFFITEM *pos = ctxt.GetFirstDiffPosition();
	while (pos != nullptr)
	{
		DIFFITEM *const current = pos;
		const DIFFITEM &di = ctxt.GetNextDiffPosition(pos);

		FolderCompareItem item;
		item.engineItem = current;
		item.parent = placeOf.value(di.GetParentLink(), -1);
		placeOf.insert(current, static_cast<int>(result.items.size()));
		int side = 0;
		while (side < sides - 1 && !di.diffcode.exists(side))
			++side;
		item.name = sideString(di.diffFileInfo[side].filename.get());
		item.folder = sideString(di.diffFileInfo[side].path.get());
		item.isDir = di.diffcode.isDirectory();
		item.category = classify(di, sides);
		if (di.diffcode.isText())
			item.fileType = FolderCompareItem::TextFiles;
		else if (di.diffcode.isBin())
			item.fileType = FolderCompareItem::BinaryFiles;
		else if (di.diffcode.isImage())
			item.fileType = FolderCompareItem::ImageFiles;
		item.exprDiff = di.diffcode.isExprDiff();
		if (sides > 2 && (item.category == FolderCompareItem::Different
			|| item.category == FolderCompareItem::MissingLeft
			|| item.category == FolderCompareItem::MissingMiddle
			|| item.category == FolderCompareItem::MissingRight))
			item.threeWay = threeWayInfo(di);

		PathContext files;
		ctxt.GetComparePaths(di, files);
		for (int i = 0; i < sides; ++i)
		{
			if (!di.diffcode.exists(i))
				continue;
			item.path[i] = sideString(files[i]);
			item.size[i] = di.diffFileInfo[i].size == DirItem::FILE_SIZE_NONE
				? -1 : static_cast<qint64>(di.diffFileInfo[i].size);
			item.mtime[i] = QDateTime::fromSecsSinceEpoch(
				static_cast<qint64>(di.diffFileInfo[i].mtime.epochTime()));
		}

		switch (item.category)
		{
		case FolderCompareItem::Identical: ++result.identical; break;
		case FolderCompareItem::Different:
		case FolderCompareItem::MissingLeft:
		case FolderCompareItem::MissingMiddle:
		case FolderCompareItem::MissingRight: ++result.different; break;
		case FolderCompareItem::LeftOnly:
		case FolderCompareItem::MiddleOnly:
		case FolderCompareItem::RightOnly: ++result.unique; break;
		default: break;
		}
		result.items.append(item);
	}

	// context holds pointers to objects owned here/by the job; detach them
	ctxt.SetAbortable(nullptr);
	filter->SetDiffContext(nullptr); // the filter may outlive this context
	ctxt.m_piFilterGlobal = nullptr;
	ctxt.m_pImgfileFilter = nullptr; // a local of this call
	ctxt.m_pCompareStats = nullptr;
	result.context = context;

	result.aborted = job->abortRequested();
	result.ok = true;
	return result;
}

FolderDisplayFilter::FolderDisplayFilter()
	: m_helper(std::make_unique<FileFilterHelper>())
{
}

FolderDisplayFilter::~FolderDisplayFilter() = default;

void FolderDisplayFilter::setMask(const QString &mask)
{
	m_helper->SetMaskOrExpression(mask.toStdString());
	// the parsed expressions are new ones: they need the context again
	m_helper->SetDiffContext(m_context.get());
}

QString FolderDisplayFilter::mask() const
{
	return QString::fromStdString(m_helper->GetMaskOrExpression());
}

bool FolderDisplayFilter::isEmpty() const
{
	return m_helper->IsEmpty();
}

QStringList FolderDisplayFilter::errors() const
{
	QStringList errors;
	for (const FileFilterErrorInfo *error : m_helper->GetErrorList())
		errors.append(formatFilterError(*error));
	return errors;
}

void FolderDisplayFilter::bind(const FolderCompareResult &result)
{
	// held here too: the expressions keep a plain pointer to it
	m_context = result.context;
	m_helper->SetDiffContext(m_context.get());
}

bool FolderDisplayFilter::includes(const FolderCompareItem &item) const
{
	if (item.engineItem == nullptr || m_context == nullptr)
		return true;
	const DIFFITEM &di = *item.engineItem;
	return di.diffcode.isDirectory() ? m_helper->includeDir(di)
		: m_helper->includeFile(di);
}

void updateEngineItem(const FolderCompareResult &result,
	const FolderCompareItem &item, const bool exists[3],
	FolderCompareItem::Category category, int differences)
{
	CDiffContext *ctxt = result.context.get();
	DIFFITEM *di = item.engineItem;
	if (ctxt == nullptr || di == nullptr)
		return;

	const int sides = ctxt->GetCompareDirs();
	for (int i = 0; i < sides; ++i)
	{
		// the side flags, then size, date and attributes read again from
		// the disk (cleared for a side the item is no longer on)
		if (exists[i])
			di->diffcode.setSideFlag(i);
		else
			di->diffcode.unsetSideFlag(i);
		ctxt->UpdateStatusFromDisk(di, i);
	}

	// the result: identical after a 2-way copy or a save that left no
	// difference, different after one that did, otherwise not compared
	// (SetDiffCompare(di, DIFFCODE::NOCMP))
	unsigned code = DIFFCODE::NOCMP;
	if (category == FolderCompareItem::Identical)
		code = DIFFCODE::SAME;
	else if (category == FolderCompareItem::Different)
		code = DIFFCODE::DIFF;
	ctxt->SetDiffStatusCode(di, code, DIFFCODE::COMPAREFLAGS);

	if (differences >= 0)
		di->nsdiffs = differences;
	else if (code == DIFFCODE::SAME)
		ctxt->SetDiffCounts(di, 0, 0);
	else
	{
		di->nsdiffs = CDiffContext::DIFFS_UNKNOWN_QUICKCOMPARE;
		di->nidiffs = CDiffContext::DIFFS_UNKNOWN_QUICKCOMPARE;
	}
}

QString itemNameText(const FolderCompareResult &result, const FolderCompareItem &item)
{
	const DIFFITEM *di = item.engineItem;
	const CDiffContext *ctxt = result.context.get();
	if (di == nullptr || ctxt == nullptr)
		return item.name;
	const int nDirs = ctxt->GetCompareDirs();
	bool bExist[3] = {};
	for (int i = 0; i < nDirs; i++)
		bExist[i] = di->diffcode.exists(i) && !di->diffFileInfo[i].filename.get().empty();
	bool bIsSameName = true;
	int index = -1;
	for (int i = 0; i < nDirs; i++)
	{
		if (bExist[i])
		{
			if (index == -1)
				index = i;
			else if (di->diffFileInfo[i].filename != di->diffFileInfo[index].filename)
			{
				bIsSameName = false;
				break;
			}
		}
	}
	if (bIsSameName)
		return item.name;
	const auto name = [di](int i) { return sideString(di->diffFileInfo[i].filename.get()); };
	if (nDirs < 3)
		return name(0) + QLatin1Char('|') + name(1);
	const QString none = QCoreApplication::translate("FolderCompareView", "<None>");
	return (bExist[0] ? name(0) : none) + QLatin1Char('|')
		+ (bExist[1] ? name(1) : none) + QLatin1Char('|')
		+ (bExist[2] ? name(2) : none);
}

QString itemFolderText(const FolderCompareResult &result, const FolderCompareItem &item)
{
	const DIFFITEM *di = item.engineItem;
	const CDiffContext *ctxt = result.context.get();
	if (di == nullptr || ctxt == nullptr)
		return item.folder;
	const int nDirs = ctxt->GetCompareDirs();
	QString paths[3];
	bool same = true;
	for (int i = 0; i < nDirs; ++i)
	{
		paths[i] = sideString(di->diffFileInfo[i].path.get());
		// (compare_logical: without case)
		same = same && paths[i].compare(paths[0], Qt::CaseInsensitive) == 0;
	}
	if (same)
		return item.folder;
	QStringList joined;
	for (int i = 0; i < nDirs; ++i)
		joined.append(paths[i].isEmpty() ? QStringLiteral("./") : paths[i]);
	return joined.join(QLatin1Char('|'));
}

int renameMoveGroup(const FolderCompareItem &item)
{
	return item.engineItem != nullptr ? item.engineItem->renameMoveGroupId : -1;
}

QString renamedMovedText(const FolderCompareResult &result, const FolderCompareItem &item)
{
	const DIFFITEM *di = item.engineItem;
	const CDiffContext *ctxt = result.context.get();
	if (di == nullptr || ctxt == nullptr || !ctxt->m_pRenameMoveDetection
		|| di->renameMoveGroupId == -1)
		return {};
	const RenameMoveDetection &detection = *ctxt->m_pRenameMoveDetection;
	const int nDirs = ctxt->GetCompareDirs();
	bool moved = false;
	bool renamed = false;
	detection.CheckMovedOrRenamed(*ctxt, *di, moved, renamed);
	QString label;
	if (renamed && !moved)
		label = QCoreApplication::translate("FolderCompareView", "Renamed");
	else if (moved && !renamed)
		label = QCoreApplication::translate("FolderCompareView", "Moved");
	else
		label = QCoreApplication::translate("FolderCompareView", "Renamed/Moved");
	QStringList files;
	for (int side = 0; side < nDirs; ++side)
	{
		const std::vector<const DIFFITEM *> sideItems = detection.GetRenameMoveGroupItemsForSide(*di, side);
		if (sideItems.empty() || sideItems.size() > 1)
			files.append(QCoreApplication::translate("FolderCompareView", "(%1 items)")
				.arg(sideItems.size()));
		else
			files.append(sideString(sideItems.front()->diffFileInfo[side].GetFile()));
	}
	return QCoreApplication::translate("FolderCompareView", "%1 (set %2): ")
		.arg(label).arg(di->renameMoveGroupId + 1) + files.join(QStringLiteral(" | "));
}

bool itemPathsDiffer(const FolderCompareItem &item)
{
	return item.engineItem != nullptr
		&& (item.engineItem->diffcode.diffcode & DIFFCODE::PATHMISMATCH) != 0;
}

QList<QStringList> renamedMovedSidePaths(const FolderCompareResult &result,
	const FolderCompareItem &item)
{
	QList<QStringList> sides;
	const DIFFITEM *di = item.engineItem;
	const CDiffContext *ctxt = result.context.get();
	if (di == nullptr || ctxt == nullptr || !ctxt->m_pRenameMoveDetection)
		return sides;
	for (int side = 0; side < ctxt->GetCompareDirs(); ++side)
	{
		QStringList paths;
		for (const DIFFITEM *other : ctxt->m_pRenameMoveDetection->GetRenameMoveGroupItemsForSide(*di, side))
		{
			PathContext files;
			ctxt->GetComparePaths(*other, files);
			paths.append(sideString(files[side]));
		}
		sides.append(paths);
	}
	return sides;
}

void removeFromRenameMoveGroup(const FolderCompareResult &result, const FolderCompareItem &item)
{
	CDiffContext *ctxt = result.context.get();
	if (item.engineItem != nullptr && ctxt != nullptr && ctxt->m_pRenameMoveDetection
		&& item.engineItem->renameMoveGroupId != -1)
		ctxt->m_pRenameMoveDetection->RemoveItemFromGroup(item.engineItem);
}

} // namespace lm
