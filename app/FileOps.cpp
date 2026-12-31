// SPDX-License-Identifier: GPL-3.0-or-later
#include "pch.h"
#include "FileOps.h"
#include "EngineOptions.h"
#include "MessageBoxes.h"
#include "OptionsDialog.h"
#include "SandboxAccess.h"
#ifdef Q_OS_MACOS
#include "MacPlatform.h"
#endif

#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QCoreApplication>
#include <QProcess>

#include "Environment.h"
#include "OptionsDef.h"
#include "OptionsMgr.h"

#ifdef LM_HAVE_PORTAL
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusUnixFileDescriptor>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace lm
{

namespace
{

bool &trashPortalForTest()
{
	static bool on = false;
	return on;
}

#ifdef LM_HAVE_PORTAL
/** org.freedesktop.portal.Trash's TrashFile, handed the file open for
    reading and writing (what the portal asks of an application allowed
    to trash it), a folder as a path only, as GLib's
    g_trash_portal_trash_file opens them. The portal takes no path opened
    without following a link, and following one would trash what it
    points to: a link is not trashed. */
bool trashThroughPortal(const QString &path)
{
	const QByteArray name = QFile::encodeName(path);
	int fd = ::open(name.constData(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
#ifdef O_PATH
	if (fd < 0 && errno == EISDIR)
		fd = ::open(name.constData(), O_PATH | O_CLOEXEC);
#endif
	if (fd < 0)
		return false;
	QDBusMessage call = QDBusMessage::createMethodCall(
		QStringLiteral("org.freedesktop.portal.Desktop"),
		QStringLiteral("/org/freedesktop/portal/desktop"),
		QStringLiteral("org.freedesktop.portal.Trash"), QStringLiteral("TrashFile"));
	call << QVariant::fromValue(QDBusUnixFileDescriptor(fd)); // a copy of it
	::close(fd);
	// 1 when the file went to the Trash, 0 when it did not
	const QDBusMessage reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 30000);
	return reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()
		&& reply.arguments().constFirst().toUInt() == 1;
}
#endif

} // namespace

bool moveToTrash(const QString &path)
{
#ifdef LM_HAVE_PORTAL
	// a Flatpak sandbox: its Trash would be the sandbox's own folder,
	// another mount the files cannot be moved to (GLib's
	// glib_should_use_portal looks for the same file)
	static const bool sandboxed = QFile::exists(QStringLiteral("/.flatpak-info"));
	if (sandboxed || trashPortalForTest())
		return trashThroughPortal(path);
#endif
	return QFile::moveToTrash(path);
}

void setTrashPortalForTest(bool on)
{
	trashPortalForTest() = on;
}

bool copyRecursively(const QString &src, const QString &dst)
{
	const QFileInfo info(src);
	if (info.isDir())
	{
		if (!QDir().mkpath(dst))
			return false;
		const QDir dir(src);
		const QFileInfoList entries = dir.entryInfoList(
			QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
		for (const QFileInfo &entry : entries)
		{
			if (!copyRecursively(entry.filePath(), dst + QLatin1Char('/') + entry.fileName()))
				return false;
		}
		return true;
	}
	// what is written over goes through the Trash, recoverable, unless
	// Options > System says not to use it
	if (QFile::exists(dst))
	{
		if (lm::useRecycleBin())
			moveToTrash(dst);
		else
			QFile::remove(dst);
	}
	if (!QDir().mkpath(QFileInfo(dst).path()))
		return false;
	return QFile::copy(src, dst);
}

BackupResult makeBackup(bool folder, const QString &path)
{
	BackupResult result;
	COptionsMgr *mgr = GetOptionsMgr();
	if (mgr == nullptr
		|| !mgr->GetBool(folder ? OPT_BACKUP_FOLDERCMP : OPT_BACKUP_FILECMP))
		return result;
	// nothing to keep of a file that is not there yet
	const QFileInfo source(path);
	if (!source.isFile())
		return result;
	result.attempted = true;
	result.success = false;

	// paths::SplitFilename's parts: the folder, the name up to its last
	// dot and what follows that dot (Qt's, as a name here may hold the
	// colon or the backslash upstream splits at)
	QString folderPath = source.absolutePath();
	QString name = source.completeBaseName();
	QString ext = source.suffix();

	// the global backup folder, made when missing; an empty one is the
	// file's own folder
	const int location = mgr->GetInt(OPT_BACKUP_LOCATION);
	if (location == 1)
	{
		const String global = mgr->GetString(OPT_BACKUP_GLOBALFOLDER);
		if (!global.empty())
		{
			// paths::GetLongPath: its %VAR% expanded, fully qualified
			folderPath = QDir::cleanPath(QDir(QString::fromStdString(
				env::ExpandEnvironmentVariables(global))).absolutePath());
			if (!QDir().mkpath(folderPath))
				return result;
		}
	}
	else if (location != 0)
		return result;

	if (mgr->GetBool(OPT_BACKUP_ADD_BAK))
	{
		// no dot of its own when the file has no extension
		if (!ext.isEmpty())
			ext += QLatin1Char('.');
		ext += QStringLiteral("bak");
	}
	if (mgr->GetBool(OPT_BACKUP_ADD_TIME))
		name += QLatin1Char('-')
			+ QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMddHHmmss"));
	if (!ext.isEmpty())
		name += QLatin1Char('.') + ext;
	result.backupPath = QDir(folderPath).filePath(name);

	// CopyFile over a backup already there, never over the file itself
	// (neither .bak nor the time, in the file's own folder): it fails as
	// upstream's does, the file untouched
	const QFileInfo backup(result.backupPath);
	if (backup.exists() && backup.canonicalFilePath() == source.canonicalFilePath())
		return result;
	if (backup.exists() && !QFile::remove(result.backupPath))
		return result;
	if (!QFile::copy(path, result.backupPath))
		return result;
	// and as CopyFile does, the copy keeps the file's modification time
	QFile copied(result.backupPath);
	if (copied.open(QIODevice::Append))
		copied.setFileTime(source.lastModified(), QFileDevice::FileModificationTime);
	result.success = true;
	return result;
}

bool createBackup(QWidget *parent, bool folder, const QString &path)
{
	BackupResult result = makeBackup(folder, path);
	// in the App Sandbox, a file opened alone leaves its folder shut: the
	// folder asked for, once, and the backup made again (LibreMerge's own)
	if (!result.success && result.attempted && !result.backupPath.isEmpty() && inAppSandbox())
	{
		const QString where = QFileInfo(result.backupPath).absolutePath();
		if (!QFileInfo(where).isWritable()
			&& requestFolderAccess(parent, where, QCoreApplication::translate("FileOps",
				"To keep the backup beside the file, LibreMerge needs your permission "
				"to write in its folder:\n%1\n\n"
				"Click Allow to give it, or pick a folder above it.")
				.arg(QDir::toNativeSeparators(where))))
			result = makeBackup(folder, path);
	}
	if (result.success || !result.attempted)
		return true;
	QString file = path;
	if (!result.backupPath.isEmpty())
		file += QStringLiteral("\n(→ ") + result.backupPath + QLatin1Char(')');
	return askContinueWithoutBackup(parent, file);
}

QDateTime timeToPreserve(const QString &path)
{
	const QFileInfo info(path);
	return OptionsDialog::preserveFileTime() && info.exists()
		? info.lastModified() : QDateTime();
}

void restoreFileTime(const QString &path, const QDateTime &time)
{
	if (!time.isValid())
		return;
	// like CMergeDoc::DoSave, a failure here does not fail the save
	QFile file(path);
	if (file.open(QIODevice::Append))
		file.setFileTime(time, QFileDevice::FileModificationTime);
}

FileStamp fileStamp(const QString &path)
{
	FileStamp stamp;
	const QFileInfo info(path);
	if (!path.isEmpty() && info.exists())
	{
		stamp.modified = info.lastModified();
		stamp.size = info.size();
	}
	return stamp;
}

FileChange fileChangedOnDisk(const QString &path, const FileStamp &stamp)
{
	// "we assume file existed, so disappearing means removal"
	const QFileInfo info(path);
	if (path.isEmpty() || !info.exists())
		return FileChange::Removed;
	// any time difference counts, but one of up to two seconds with
	// Options > Compare > Folder's "Ignore time differences less than 3
	// seconds" (OPT_IGNORE_SMALL_FILETIME, SmallTimeDiff), as each of
	// WinMerge's windows checks its files
	COptionsMgr *mgr = GetOptionsMgr();
	const qint64 tolerance = mgr != nullptr && mgr->GetBool(OPT_IGNORE_SMALL_FILETIME) ? 2000 : 0;
	const QDateTime modified = info.lastModified();
	const bool timeChanged = tolerance == 0 || !stamp.modified.isValid()
		? modified != stamp.modified
		: qAbs(modified.msecsTo(stamp.modified)) > tolerance;
	if (timeChanged || info.size() != stamp.size)
		return FileChange::Changed;
	return FileChange::NoChange;
}

namespace
{
std::function<QString(const QString &)> s_saveAsAnswer;
std::function<QString(const QString &)> s_openAnswer;
}

QString askSaveAsPath(QWidget *parent, const QString &title, const QString &start,
	const QString &filter)
{
	if (s_saveAsAnswer)
		return s_saveAsAnswer(start);
	const QString path = QFileDialog::getSaveFileName(parent, title, start, filter);
	// in the App Sandbox, written beyond Qt's files too
	if (!path.isEmpty())
		holdAccess(path);
	return path;
}

void setSaveAsPathForTest(std::function<QString(const QString &)> answer)
{
	s_saveAsAnswer = std::move(answer);
}

QString askOpenPath(QWidget *parent, const QString &title, const QString &start,
	const QString &filter)
{
	if (s_openAnswer)
		return s_openAnswer(start);
	return QFileDialog::getOpenFileName(parent, title, start, filter);
}

void setOpenPathForTest(std::function<QString(const QString &)> answer)
{
	s_openAnswer = std::move(answer);
}

namespace
{
std::function<bool(const QStringList &)> &externalEditorForTest()
{
	static std::function<bool(const QStringList &)> run;
	return run;
}
} // namespace

QStringList externalEditorCommand(const QString &file, int line)
{
	COptionsMgr *mgr = GetOptionsMgr();
	QString command = QString::fromStdString(env::ExpandEnvironmentVariables(mgr != nullptr
		? mgr->GetString(OPT_EXT_EDITOR_CMD) : defaultExternalEditor().toStdString()));
	command.replace(QLatin1String("$linenum"), QString::number(line));
	// upstream's quoting: the file in quotes where $file is, the closing
	// one before the next blank after it; or the file at the end
	const int at = command.indexOf(QLatin1String("$file"));
	if (at >= 0)
	{
		const QString quoted = QLatin1Char('"') + file;
		command.replace(QLatin1String("$file"), quoted);
		const int blank = command.indexOf(QLatin1Char(' '), at + quoted.size());
		if (blank >= 0)
			command.insert(blank, QLatin1Char('"'));
		else
			command += QLatin1Char('"');
	}
	else
		command += QStringLiteral(" \"") + file + QLatin1Char('"');
	// CreateProcess takes a command line; here it is split as a shell would
	return QProcess::splitCommand(command);
}

#ifdef Q_OS_MACOS
bool openThroughLaunchServices(const QStringList &command, bool *started)
{
	if (command.isEmpty() || (command.first() != QLatin1String("/usr/bin/open")
			&& command.first() != QLatin1String("open")))
		return false;
	QString app;
	QStringList files;
	for (qsizetype i = 1; i < command.size(); ++i)
	{
		const QString &argument = command.at(i);
		if (argument == QLatin1String("-a") && i + 1 < command.size())
			app = command.at(++i);
		else if (argument == QLatin1String("-e"))
			app = QStringLiteral("/System/Applications/TextEdit.app");
		else if (argument.startsWith(QLatin1Char('-')))
			continue; // -t, the default text editor; -g, -n, -F, -W
		else
			files.append(argument);
	}
	if (!app.isEmpty())
	{
		app = applicationPath(app);
		if (app.isEmpty())
		{
			*started = false;
			return true;
		}
	}
	*started = openWithApplication(files, app);
	return true;
}
#endif

void setExternalEditorForTest(std::function<bool(const QStringList &)> run)
{
	externalEditorForTest() = std::move(run);
}

bool openInExternalEditor(QWidget *parent, const QString &file, int line)
{
	const QStringList command = externalEditorCommand(file, line);
	bool started = false;
	bool done = false;
	if (externalEditorForTest())
	{
		started = externalEditorForTest()(command);
		done = true;
	}
#ifdef Q_OS_MACOS
	// the App Sandbox runs no open, LaunchServices does it
	else if (inAppSandbox())
		done = openThroughLaunchServices(command, &started);
#endif
	if (!done)
		started = !command.isEmpty() && QProcess::startDetached(command.first(), command.mid(1));
	if (!started)
		showError(parent, QCoreApplication::translate("FileOps",
			"Failed to execute external editor: %1").arg(command.join(QLatin1Char(' '))));
	return started;
}

QString nearestExistingFolder(const QString &path)
{
	QString folder = QFileInfo(path).absolutePath();
	while (!QFileInfo(folder).isDir())
	{
		const QString above = QFileInfo(folder).absolutePath();
		if (above == folder)
			break;
		folder = above;
	}
	return folder;
}

bool canWriteFile(const QString &path)
{
	const QFileInfo info(path);
	if (!info.absoluteDir().exists())
		return QFileInfo(nearestExistingFolder(path)).isWritable();
	const bool existed = info.exists();
	QFile probe(path);
	if (!probe.open(QIODevice::Append))
		return false;
	probe.close();
	if (!existed)
		QFile::remove(path);
	return true;
}

void ensureWriteAccess(QWidget *parent, const QString &path, const QString &reason)
{
	if (!inAppSandbox())
		return;
	resumeAccess(path);
	if (!canWriteFile(path))
	{
		const QString where = nearestExistingFolder(path);
		requestFolderAccess(parent, where, reason.arg(QDir::toNativeSeparators(where)));
	}
}

} // namespace lm
