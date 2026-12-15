// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <QDateTime>
#include <QString>

class QWidget;

namespace lm
{

/** Copy a file or directory tree; an existing destination file is moved
    to the Trash first (recoverable overwrite). */
bool copyRecursively(const QString &src, const QString &dst);

/** Move a file or a folder to the Trash (WinMerge's FOF_ALLOWUNDO). In a
    Flatpak sandbox QFile::moveToTrash reaches no Trash of the user's, so
    the request goes to the Trash portal there, as GLib's g_file_trash
    does in one. */
bool moveToTrash(const QString &path);
/** Send the requests to the portal outside a sandbox too (for tests). */
void setTrashPortalForTest(bool on);

/** What became of a backup (FileSaveHelper::BackupResult). */
struct BackupResult
{
	bool attempted = false; ///< the options asked for one, and the file is there
	bool success = true;
	QString backupPath;     ///< where it went, or would have gone
};
/** FileSaveHelper::CreateBackup: a copy of a file before a file
    comparison saves over it (folder false) or a folder comparison copies
    over it (folder true), when Options > Backup Files asks for one there:
    in the file's own folder or the global backup folder (made when
    missing), its name with the time (-YYYYMMDDhhmmss) and .bak, each
    when asked. */
BackupResult makeBackup(bool folder, const QString &path);
/** CMergeApp::CreateBackup: makeBackup, and when the backup fails, the
    question whether to go on without it, which "Don't ask this question
    again" can answer from then on. False when the answer is No. */
bool createBackup(QWidget *parent, bool folder, const QString &path);

/** The modification time a file had before a save, when the "Preserve
    file time" option (WinMerge's OPT_PRESERVE_FILETIMES) is on; an
    invalid time otherwise, or when the file does not exist yet. */
QDateTime timeToPreserve(const QString &path);
/** Put a saved file's modification time back to the one from
    timeToPreserve; an invalid time leaves the file alone. */
void restoreFileTime(const QString &path, const QDateTime &time);

/** A file's modification time and size as a comparison found them when
    it loaded or last saved the file (WinMerge's DiffFileInfo, kept in
    m_pRescanFileInfo and m_pSaveFileInfo). */
struct FileStamp
{
	QDateTime modified;
	qint64 size = -1;

	bool operator==(const FileStamp &other) const
	{
		return modified == other.modified && size == other.size;
	}
	bool operator!=(const FileStamp &other) const { return !(*this == other); }
};
FileStamp fileStamp(const QString &path);

enum class FileChange
{
	NoChange,
	Changed, ///< another time or size than the stamp's
	Removed, ///< no such file (an untitled pane's empty path included)
};
/** WinMerge's IsFileChangedOnDisk: what happened to a file since its
    stamp was taken. */
FileChange fileChangedOnDisk(const QString &path, const FileStamp &stamp);

/** The Save As dialog: where an untitled pane (or one Qt cannot write
    back) goes; empty when cancelled. */
QString askSaveAsPath(QWidget *parent, const QString &title,
	const QString &start = QString(), const QString &filter = QString());
/** For tests: answer the Save As dialog with this instead. */
void setSaveAsPathForTest(std::function<QString(const QString &start)> answer);
/** The Open dialog for one file; empty when cancelled. */
QString askOpenPath(QWidget *parent, const QString &title,
	const QString &start = QString(), const QString &filter = QString());
/** For tests: answer the Open dialog with this instead. */
void setOpenPathForTest(std::function<QString(const QString &start)> answer);

/** CMergeApp::OpenFileToExternalEditor: the file opens in the editor of
    Options > System, its %VAR% variables expanded, $linenum the line and
    $file the file (put at the end when the command does not say where);
    an error box when it cannot start. */
#ifdef Q_OS_MACOS
/** open's command line (/usr/bin/open -t, -e or -a an application, and the
    files), done through LaunchServices, as the App Sandbox runs no open:
    false for another command; started, whether the application was asked
    to open the files. */
bool openThroughLaunchServices(const QStringList &command, bool *started);
#endif

bool openInExternalEditor(QWidget *parent, const QString &file, int line = 1);
/** The command it would start (for tests): the program and its
    arguments. */
QStringList externalEditorCommand(const QString &file, int line);
/** Start nothing, hand the command here instead (for tests); an empty
    function starts it again. */
void setExternalEditorForTest(std::function<bool(const QStringList &command)> run);

/** The folder a file is in, or the nearest one above it that exists. */
QString nearestExistingFolder(const QString &path);
/** Whether a file can be written where it goes (a patch, a report): the
    file opened to append and closed, gone again if it was not there; in
    the App Sandbox a folder's permissions do not tell. */
bool canWriteFile(const QString &path);
/** In the App Sandbox, a file about to be written to a path typed by
    hand: the user asked for its folder, with the reason, when LibreMerge
    cannot write there yet. Nothing outside the sandbox. */
void ensureWriteAccess(QWidget *parent, const QString &path, const QString &reason);

} // namespace lm
