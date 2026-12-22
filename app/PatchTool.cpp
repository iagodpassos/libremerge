// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"

#include "PatchTool.h"
#include "EngineOptions.h"
#include "FileOps.h"
#include "MessageBoxes.h"
#include "PatchDialog.h"
#include "SandboxAccess.h"

#include "CompareOptions.h"
#include "DiffWrapper.h"
#include "DirItem.h"
#include "DirTravel.h"
#include "DiffList.h"
#include "FileTransform.h"
#include "FileTextEncoding.h"
#include "OptionsDef.h"
#include "OptionsMgr.h"
#include "UniFile.h"
#include "codepage_detect.h"
#include "paths.h"

#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QUrl>

namespace
{

std::function<bool(PatchDialog *)> &dialogForTest()
{
	static std::function<bool(PatchDialog *)> answer;
	return answer;
}

String toEngine(const QString &text)
{
	return text.toStdString();
}

/** CPatchTool::AddFilesToList: a pair of the folders' walk, by the files'
    full paths and their names under the folders the walk started in. */
void addFilesToList(const String &dir1, const String &dir2, const DirItem *ent1,
	const DirItem *ent2, QList<lm::PatchFiles> *fileList)
{
	if (ent1 == nullptr && ent2 == nullptr)
		return;
	// upstream's backslash, the separator here
	static const String separator = _T("/");
	lm::PatchFiles files;
	if (ent1 != nullptr)
	{
		files.lfile = QString::fromStdString(ent1->path.get() + separator + ent1->filename.get());
		files.pathLeft = QString::fromStdString(
			(dir1.empty() ? String() : dir1 + separator) + ent1->filename.get());
	}
	if (ent2 != nullptr)
	{
		files.rfile = QString::fromStdString(ent2->path.get() + separator + ent2->filename.get());
		files.pathRight = QString::fromStdString(
			(dir2.empty() ? String() : dir2 + separator) + ent2->filename.get());
	}
	fileList->append(files);
}

/** CPatchTool::GetItemsForPatchList (written after DirScan_GetItems): the
    two folders' subfolders first, walked the same way, then their files,
    paired by name without regard to case. */
void getItemsForPatchList(const String root[2], const String subdir[2],
	QList<lm::PatchFiles> *fileList)
{
	String dir[2] = { root[0], root[1] };
	String subprefix[2];
	if (!subdir[0].empty())
	{
		for (int i = 0; i < 2; ++i)
		{
			dir[i] = paths::ConcatPath(dir[i], subdir[i]);
			subprefix[i] = subdir[i] + _T("/");
		}
	}

	DirItemArray dirs[2], files[2];
	for (int i = 0; i < 2; ++i)
		DirTravel::LoadAndSortFiles(dir[i], &dirs[i], &files[i], false);
	if (dirs[0].empty() && files[0].empty() && dirs[1].empty() && files[1].empty())
		return;

	size_t i = 0, j = 0;
	while (i < dirs[0].size() || j < dirs[1].size())
	{
		bool first = false, second = false;
		if (i < dirs[0].size() && (j == dirs[1].size()
				|| collstr(dirs[0][i].filename, dirs[1][j].filename, false) < 0))
			first = true;
		else if (j < dirs[1].size() && (i == dirs[0].size()
				|| collstr(dirs[1][j].filename, dirs[0][i].filename, false) < 0))
			second = true;
		else
			first = second = true;
		// a folder on one side only is walked on the other as well, where
		// it lists nothing: its files come out on their side alone
		const String leftSub = subprefix[0]
			+ (first ? dirs[0][i].filename.get() : dirs[1][j].filename.get());
		const String rightSub = subprefix[1]
			+ (second ? dirs[1][j].filename.get() : dirs[0][i].filename.get());
		const String newSubdir[2] = { leftSub, rightSub };
		getItemsForPatchList(root, newSubdir, fileList);
		if (first)
			++i;
		if (second)
			++j;
	}

	i = 0, j = 0;
	while (true)
	{
		if (i < files[0].size() && (j == files[1].size()
				|| collstr(files[0][i].filename, files[1][j].filename, false) < 0))
		{
			addFilesToList(subdir[0], subdir[1], &files[0][i], nullptr, fileList);
			++i;
			continue;
		}
		if (j < files[1].size() && (i == files[0].size()
				|| collstr(files[0][i].filename, files[1][j].filename, false) > 0))
		{
			addFilesToList(subdir[0], subdir[1], nullptr, &files[1][j], fileList);
			++j;
			continue;
		}
		if (i < files[0].size())
		{
			addFilesToList(subdir[0], subdir[1], &files[0][i], &files[1][j], fileList);
			++i;
			++j;
			continue;
		}
		break;
	}
}

/** A side's file as diff opens it: the null device for none, and for the
    names Windows gives it, which open no file here. */
String fileToOpen(const QString &file)
{
	if (file.isEmpty() || paths::IsNullDeviceName(toEngine(file)))
		return paths::NATIVE_NULL_DEVICE_NAME;
	return toEngine(file);
}

/** The patch file read back as text, in the encoding its content gives
    (the copy to the clipboard: codepage_detect::Guess, UniMemFile). */
QString patchText(const QString &path)
{
	UniMemFile file;
	if (!file.OpenReadOnly(toEngine(path)))
		return QString();
	const FileTextEncoding encoding = codepage_detect::Guess(toEngine(path),
		GetOptionsMgr()->GetInt(OPT_CP_DETECT));
	file.SetUnicoding(encoding.m_unicoding);
	file.SetCodepage(encoding.m_codepage);
	file.SetBom(encoding.m_bom);
	if (encoding.m_bom)
		file.ReadBom();
	String lines;
	file.ReadStringAll(lines);
	file.Close();
	return QString::fromStdString(lines);
}

/** Whether two paths name the same file (the patch file written over a
    file of the patch before it is read). */
bool sameFile(const QString &a, const QString &b)
{
	if (a.isEmpty() || b.isEmpty())
		return false;
	const QFileInfo first(a), second(b);
	if (first.exists() && second.exists())
		return first.canonicalFilePath() == second.canonicalFilePath();
	return QDir::cleanPath(first.absoluteFilePath()) == QDir::cleanPath(second.absoluteFilePath());
}

} // namespace

namespace lm
{

void PatchFiles::swapSides()
{
	std::swap(lfile, rfile);
	std::swap(pathLeft, pathRight);
	std::swap(tablePropsLeft, tablePropsRight);
	if (!prediffer.isEmpty())
	{
		PrediffingInfo info(prediffer.toStdString());
		info.SwapPanes(0, 1);
		prediffer = QString::fromStdString(info.GetPluginPipeline());
	}
	if (!aligner.isEmpty())
	{
		AligningInfo info(aligner.toStdString());
		info.SwapPanes(0, 1);
		aligner = QString::fromStdString(info.GetPluginPipeline());
	}
}

QStringList patchHistoryKeys()
{
	return { QStringLiteral("Files/DiffFileResult"), QStringLiteral("Files/DiffFile1"),
		QStringLiteral("Files/DiffFile2"), QStringLiteral("PatchCreator/DiffContext") };
}

QList<PatchFiles> patchWorkList(const QList<PatchFiles> &items)
{
	QList<PatchFiles> fileList;
	for (const PatchFiles &item : items)
	{
		if (!item.checked)
			continue;
		if (QFileInfo(item.lfile).isDir() && QFileInfo(item.rfile).isDir())
		{
			// the files of two folders, walked
			String lfile = toEngine(item.lfile);
			String rfile = toEngine(item.rfile);
			paths::normalize(lfile);
			paths::normalize(rfile);
			const String root[2] = {
				item.pathLeft.isEmpty() ? String() : paths::GetParentPath(lfile),
				item.pathRight.isEmpty() ? String() : paths::GetParentPath(rfile) };
			const String subdir[2] = {
				item.pathLeft.isEmpty() ? lfile : toEngine(item.pathLeft),
				item.pathRight.isEmpty() ? rfile : toEngine(item.pathRight) };
			getItemsForPatchList(root, subdir, &fileList);
		}
		else
		{
			fileList.append(item);
		}
	}
	return fileList;
}

PatchWriteResult writePatchFile(const QList<PatchFiles> &files, const PatchSettings &settings)
{
	PATCHOPTIONS patchOptions;
	patchOptions.outputStyle = static_cast<enum output_style>(settings.outputStyle);
	patchOptions.nContext = settings.contextLines;
	patchOptions.bAddCommandline = settings.includeCmdLine;
	const DIFFOPTIONS diffOptions = currentDiffOptions();
	const String result = toEngine(settings.resultFile);
	const auto setUp = [&](CDiffWrapper &wrapper, bool append) {
		wrapper.SetCreatePatchFile(result);
		wrapper.SetAppendFiles(append);
		wrapper.SetPrediffer(nullptr);
		wrapper.SetAligner(nullptr);
		wrapper.EnablePlugins(GetOptionsMgr()->GetBool(OPT_PLUGINS_ENABLED));
		wrapper.SetPatchOptions(&patchOptions);
		wrapper.SetOptions(&diffOptions);
	};

	PatchWriteResult writeResult;
	CDiffWrapper header;
	setUp(header, settings.appendFile);
	header.WritePatchFileHeader(patchOptions.outputStyle, settings.appendFile);
	DIFFSTATUS headerStatus;
	header.GetDiffStatus(&headerStatus);

	for (const PatchFiles &item : files)
	{
		// a wrapper of its own for each pair, as upstream's one wrapper
		// leaves nothing of a pair to the next one since it clears the
		// binary flag on each run (647511f1c): the same patch either way
		CDiffWrapper wrapper;
		setUp(wrapper, true);
		// the aligner runs with a list of differences only (#3839)
		DiffList diffList;
		wrapper.SetCreateDiffList(&diffList);
		wrapper.SetPaths(PathContext(fileToOpen(item.lfile), fileToOpen(item.rfile)), false);
		wrapper.SetAlternativePaths(PathContext(toEngine(item.pathLeft), toEngine(item.pathRight)));
		wrapper.SetCompareFiles(PathContext(toEngine(item.lfile), toEngine(item.rfile)));
		wrapper.SetTextForAutomaticPrediff(
			toEngine(item.pathLeft.isEmpty() ? item.lfile : item.pathLeft) + _T("|")
			+ toEngine(item.pathRight.isEmpty() ? item.rfile : item.pathRight));
		wrapper.SetTableProps(0, item.tablePropsLeft);
		wrapper.SetTableProps(1, item.tablePropsRight);
		const PrediffingInfo prediffer(item.prediffer.toStdString());
		const AligningInfo aligner(item.aligner.toStdString());
		wrapper.SetPrediffer(item.prediffer.isEmpty() ? nullptr : &prediffer);
		wrapper.SetAligner(item.aligner.isEmpty() ? nullptr : &aligner);
		// a folder is no file to compare: Windows does not open it, and
		// here diff would read it and stop the application
		if (QFileInfo(item.lfile).isDir() || QFileInfo(item.rfile).isDir()
			|| !wrapper.RunFileDiff())
		{
			writeResult.diffFailed = true;
			break;
		}
		DIFFSTATUS status;
		wrapper.GetDiffStatus(&status);
		// the header's failure, as upstream's wrapper kept it
		if (headerStatus.bPatchFileFailed || status.bPatchFileFailed)
		{
			writeResult.patchFileFailed = true;
			break;
		}
		if (status.bBinaries)
			writeResult.binaryFound = true;
		else
			++writeResult.writeFileCount;
	}

	CDiffWrapper terminator;
	setUp(terminator, true);
	terminator.WritePatchFileTerminator(patchOptions.outputStyle);
	return writeResult;
}

bool createPatch(QWidget *parent, const QList<PatchFiles> &items)
{
	PatchDialog dialog(parent);
	for (const PatchFiles &item : items)
		dialog.addItem(item);
	const bool accepted = dialogForTest() ? dialogForTest()(&dialog)
		: dialog.exec() == QDialog::Accepted;
	// there must be one pair
	if (!accepted || dialog.itemCount() < 1)
		return false;
	const PatchSettings settings = dialog.settings();

	// in the App Sandbox, the files and folders typed in the dialog and
	// the folder of a result typed there are reached with the user's leave
	// (what a comparison or a Browse gave is reached already)
	if (inAppSandbox())
	{
		QStringList typed;
		for (const PatchFiles &item : dialog.items())
		{
			if (!item.checked)
				continue;
			for (const QString &side : { item.lfile, item.rfile })
				if (!side.isEmpty() && !paths::IsNullDeviceName(toEngine(side)))
					typed.append(side);
		}
		if (!ensureAccess(parent, typed))
			return false;
		ensureWriteAccess(parent, settings.resultFile, QCoreApplication::translate("PatchTool",
			"To write the patch file, LibreMerge needs your permission "
			"to write in this folder:\n%1\n\n"
			"Click Allow to give it, or pick a folder above it."));
	}

	const QString folder = QFileInfo(settings.resultFile).absolutePath();
	if (!QDir().mkpath(folder))
	{
		showError(parent, QCoreApplication::translate("PatchTool", "Folder does not exist."));
		return false;
	}

	const QList<PatchFiles> fileList = patchWorkList(dialog.items());
	if (fileList.isEmpty())
		return false;
	// the patch file is written over before the pairs are read: one of
	// them would be lost (upstream goes ahead)
	for (const PatchFiles &item : fileList)
	{
		if (sameFile(settings.resultFile, item.lfile) || sameFile(settings.resultFile, item.rfile))
		{
			showError(parent, QCoreApplication::translate("PatchTool", "The patch file cannot be one of the compared files:\n%1")
				.arg(QDir::toNativeSeparators(settings.resultFile)));
			return false;
		}
	}

	const PatchWriteResult writeResult = writePatchFile(fileList, settings);
	bool written = true;
	if (writeResult.diffFailed)
	{
		showError(parent, QCoreApplication::translate("PatchTool", "An error occurred while comparing files."));
		written = false;
	}
	else if (writeResult.patchFileFailed)
	{
		showError(parent, QCoreApplication::translate("PatchTool", "Could not write to file %1.").arg(settings.resultFile));
		written = false;
	}
	else if (writeResult.binaryFound)
	{
		showCannotCreateBinaryPatch(parent);
	}
	if (!written || writeResult.writeFileCount == 0)
		return false;

	showPatchWritten(parent, settings.resultFile);
	const bool html = settings.outputStyle == OUTPUT_HTML;
	if (settings.openToEditor)
	{
		// HTML in what opens it (shell::Open), the rest in the editor
		if (html)
			QDesktopServices::openUrl(QUrl::fromLocalFile(settings.resultFile));
		else
			openInExternalEditor(parent, settings.resultFile, 1);
	}
	if (settings.copyToClipboard)
	{
		// ClipboardUtils::PutFileAndText(AndHTML): the file, and its text
		const QString text = patchText(settings.resultFile);
		auto *data = new QMimeData;
		data->setUrls({ QUrl::fromLocalFile(settings.resultFile) });
		data->setText(text);
		if (html)
			data->setHtml(text);
		QApplication::clipboard()->setMimeData(data);
	}
	return true;
}

void setPatchDialogForTest(std::function<bool(PatchDialog *)> answer)
{
	dialogForTest() = std::move(answer);
}

} // namespace lm
