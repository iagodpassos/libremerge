// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <QList>
#include <QString>
#include <QStringList>

#include "TableProps.h"

class PatchDialog;
class QWidget;

/**
 * WinMerge's Tools > Generate Patch (CPatchTool, PatchTool.cpp): the
 * pairs of files the patch is made of, the dialog that picks them and
 * its options (PatchDialog), and the patch written through the engine's
 * CDiffWrapper, as diff's normal, context or unified output or as
 * WinMerge's HTML.
 */
namespace lm
{

/** PATCHFILES: a pair of files of the patch, and the names the patch
    gives them. */
struct PatchFiles
{
	QString title;     ///< its line in the dialog's list
	QString lfile;     ///< the first file; none (empty) is the null device
	QString pathLeft;  ///< its name in the patch, the path when empty
	QString rfile;     ///< the second file
	QString pathRight; ///< its name in the patch, the path when empty
	bool checked = true;
	int diffStatus = -1; ///< the lm::DiffImage the list shows, -1 none
	/** The comparison's prediffer and aligner pipelines (#3839), empty for
	    none; upstream's unpacker is left out, as no comparison here
	    unpacks its files. */
	QString prediffer;
	QString aligner;
	/** Each side's table layout, as the engine reads it; no table when
	    no comparison gave one (upstream leaves them unset). */
	::TableProps tablePropsLeft{};
	::TableProps tablePropsRight{};

	/** PATCHFILES::swap_sides: the files and their names, the layouts and
	    the pipelines' sides, not the title nor the image. */
	void swapSides();
};

/** What the dialog leaves for the patch (CPatchDlg's members). */
struct PatchSettings
{
	/** diffutils' output_style: 0 Normal, 1 Context, 2 Unified, 8 HTML. */
	int outputStyle = 0;
	int contextLines = 0;
	bool copyToClipboard = false;
	bool appendFile = false;
	bool openToEditor = false;
	bool includeCmdLine = false;
	QString resultFile;
};

/** CPatchTool::PatchWriteResult. */
struct PatchWriteResult
{
	bool diffFailed = false;      ///< a pair could not be compared
	bool patchFileFailed = false; ///< the patch file could not be written
	bool binaryFound = false;     ///< a pair was binary, left out
	int writeFileCount = 0;       ///< the pairs written, identical ones too
};

/** The histories of the dialog's fields (CSuperComboBox's), which Clear
    all recent items empties. */
QStringList patchHistoryKeys();

/** CPatchTool::CreatePatch: the dialog with these pairs in its list, then
    the patch, its messages, and the editor or the clipboard as asked.
    True when a patch was written. */
bool createPatch(QWidget *parent, const QList<PatchFiles> &items);

/** The pairs a patch is written from: the checked ones, and the files of
    two folders paired by name, subfolders first
    (CPatchTool::GetItemsForPatchList). */
QList<PatchFiles> patchWorkList(const QList<PatchFiles> &items);

/** CPatchTool::WritePatchFile: the header, each pair, the end. */
PatchWriteResult writePatchFile(const QList<PatchFiles> &files, const PatchSettings &settings);

/** For tests: the dialog handed here instead of shown; it answers
    whether the dialog was accepted (an empty function shows it again). */
void setPatchDialogForTest(std::function<bool(PatchDialog *dialog)> answer);

} // namespace lm
