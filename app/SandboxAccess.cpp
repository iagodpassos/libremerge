// SPDX-License-Identifier: GPL-3.0-or-later
// The Mac App Store edition's way to the user's files, in macOS's App
// Sandbox: what the user picked, dropped or opened LibreMerge with kept as
// security-scoped bookmarks, for the comparisons opened again in later
// runs (recent ones, projects, the Finder's menu); the folders the user let
// it open, listed in Options > System; and for a path it was given no
// access to, its folder asked for through an open panel that says why.
// Nothing of it outside the sandbox. WinMerge has no sandbox to reach the
// files through: this is LibreMerge's own, for the store's edition.
#include "SandboxAccess.h"

#include "MessageBoxes.h"
#ifdef Q_OS_MACOS
#include "MacPlatform.h"
#endif

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QSet>
#include <QSettings>
#include <QVariantMap>

#include <map>
#include <memory>

#include <pwd.h>
#include <unistd.h>

// what the sandbox was asked and said, for a report of a file that would
// not open: QT_LOGGING_RULES="libremerge.sandbox.debug=true"
Q_LOGGING_CATEGORY(lcSandbox, "libremerge.sandbox", QtWarningMsg)

namespace lm
{

namespace
{

const QString kAllowedFolders = QStringLiteral("Sandbox/AllowedFolders");
const QString kRemembered = QStringLiteral("Sandbox/Remembered");
const QString kPath = QStringLiteral("path");
const QString kBookmark = QStringLiteral("bookmark");
// the files and folders kept as they were opened, the most recent ones
const int kMaxRemembered = 64;

std::optional<SandboxBackend> &backendForTest()
{
	static std::optional<SandboxBackend> backend;
	return backend;
}

/** Qt's hold on the paths in use. In the sandbox, Qt keeps its own
    bookmark of what came through its dialogs, a drop or the Finder, and
    gives the access back to the process only while one of its files is
    there for the path (its security-scoped file engine, Qt 6.8 on): one
    kept for each, the comparison's own reading (diffutils, the folder
    scan) going around Qt's files. */
std::map<QString, std::unique_ptr<QFileInfo>> &heldByQt()
{
	static std::map<QString, std::unique_ptr<QFileInfo>> held;
	return held;
}

/** The paths whose access was started in this run, by the path they led
    to: each started once, stopped when forgotten. */
QSet<QString> &started()
{
	static QSet<QString> paths;
	return paths;
}

QByteArray bookmarkOf(const QString &path)
{
	if (backendForTest())
		return backendForTest()->bookmark(path);
#ifdef Q_OS_MACOS
	return securityScopedBookmark(path);
#else
	return QByteArray();
#endif
}

QString startBookmark(const QByteArray &bookmark, bool *stale)
{
	if (backendForTest())
		return backendForTest()->start(bookmark, stale);
#ifdef Q_OS_MACOS
	return startSecurityScopedAccess(bookmark, stale);
#else
	return QString();
#endif
}

void stopAccess(const QString &path)
{
	if (!started().remove(path))
		return;
	if (backendForTest())
		backendForTest()->stop(path);
#ifdef Q_OS_MACOS
	else
		stopSecurityScopedAccess(path);
#endif
}

/** The access Qt keeps for path, held for the rest of the run. */
void holdThroughQt(const QString &path)
{
	if (backendForTest() || path.isEmpty() || heldByQt().count(path) != 0)
		return;
	heldByQt().emplace(path, std::make_unique<QFileInfo>(path));
}

/** Let go of Qt's hold on folder and on what is in it. */
void releaseHeld(const QString &folder)
{
	auto &held = heldByQt();
	for (auto it = held.begin(); it != held.end();)
	{
		const QString &path = it->first;
		if (path == folder || path.startsWith(folder + QLatin1Char('/')))
			it = held.erase(it);
		else
			++it;
	}
}

bool readable(const QString &path)
{
	if (backendForTest())
		return backendForTest()->readable(path);
	return ::access(QFile::encodeName(path).constData(), R_OK) == 0;
}

bool writable(const QString &path)
{
	if (backendForTest())
		return backendForTest()->readable(path);
	return ::access(QFile::encodeName(path).constData(), W_OK) == 0;
}

QString askFolder(QWidget *parent, const QString &folder, const QString &message)
{
	if (backendForTest())
		return backendForTest()->askFolder(parent, folder, message);
#ifdef Q_OS_MACOS
	return askFolderAccess(parent, folder, message,
		QCoreApplication::translate("SandboxAccess", "Allow"));
#else
	return QString();
#endif
}

/** The user's home folder, not the container the sandbox gives as it. */
QString userHome()
{
	const passwd *user = getpwuid(getuid());
	return user != nullptr && user->pw_dir != nullptr
		? QFile::decodeName(user->pw_dir) : QDir::homePath();
}

/** A path as the sandbox knows it: absolute, its links followed when it is
    there (the open panel gives /private/tmp for /tmp). */
QString normalized(const QString &path)
{
	if (path.isEmpty())
		return QString();
	const QFileInfo info(path);
	const QString canonical = info.canonicalFilePath();
	return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

/** Whether a folder holds path, or is it. */
bool covers(const QString &folder, const QString &path)
{
	if (folder == QLatin1String("/"))
		return true;
	return path == folder || path.startsWith(folder + QLatin1Char('/'));
}

/** LibreMerge's own: its container (the home folder the sandbox gives it),
    its temporary folder and its bundle, which it reaches without asking. */
bool ownPath(const QString &path)
{
	if (backendForTest())
		return false;
	for (const QString &own : { normalized(QDir::homePath()), normalized(QDir::tempPath()),
			normalized(QCoreApplication::applicationDirPath() + QStringLiteral("/../..")) })
		if (!own.isEmpty() && covers(own, path))
			return true;
	return false;
}

struct Entry
{
	QString path;
	QByteArray bookmark;
};

QList<Entry> readEntries(const QString &key)
{
	QList<Entry> entries;
	const QVariantList list = QSettings().value(key).toList();
	for (const QVariant &value : list)
	{
		const QVariantMap map = value.toMap();
		const Entry entry{ map.value(kPath).toString(), map.value(kBookmark).toByteArray() };
		if (!entry.path.isEmpty() && !entry.bookmark.isEmpty())
			entries.append(entry);
	}
	return entries;
}

void writeEntries(const QString &key, const QList<Entry> &entries)
{
	QVariantList list;
	for (const Entry &entry : entries)
		list.append(QVariantMap{ { kPath, entry.path }, { kBookmark, entry.bookmark } });
	QSettings settings;
	if (list.isEmpty())
		settings.remove(key);
	else
		settings.setValue(key, list);
}

/** Whether a kept bookmark leads to path or to a folder above it. */
bool kept(const QString &path)
{
	for (const QString &key : { kAllowedFolders, kRemembered })
		for (const Entry &entry : readEntries(key))
			if (covers(entry.path, path))
				return true;
	return false;
}

/** Start the kept bookmarks of path and of the folders above it, the
    allowed folders first, until path can be read. A bookmark that leads
    nowhere now is dropped, one whose path moved follows it. */
bool startKept(const QString &path)
{
	for (const QString &key : { kAllowedFolders, kRemembered })
	{
		QList<Entry> entries = readEntries(key);
		bool changed = false;
		for (qsizetype i = 0; i < entries.size(); ++i)
		{
			Entry &entry = entries[i];
			if (!covers(entry.path, path) || started().contains(entry.path))
				continue;
			bool stale = false;
			const QString target = startBookmark(entry.bookmark, &stale);
			qCDebug(lcSandbox) << "start" << entry.path << "->" << target << "stale" << stale;
			if (target.isEmpty())
			{
				entries.removeAt(i--);
				changed = true;
				continue;
			}
			started().insert(target);
			if (target != entry.path || stale)
			{
				entry.path = target;
				const QByteArray renewed = bookmarkOf(target);
				if (!renewed.isEmpty())
					entry.bookmark = renewed;
				changed = true;
			}
			if (readable(path))
			{
				if (changed)
					writeEntries(key, entries);
				return true;
			}
		}
		if (changed)
			writeEntries(key, entries);
	}
	return readable(path);
}

/** Keep the access LibreMerge has now to path for later runs. */
void remember(const QString &path)
{
	const QByteArray bookmark = bookmarkOf(path);
	qCDebug(lcSandbox) << "remember" << path << "bookmark of" << bookmark.size() << "bytes";
	if (bookmark.isEmpty())
		return;
	QList<Entry> entries = readEntries(kRemembered);
	entries.removeIf([&path](const Entry &entry) { return entry.path == path; });
	entries.prepend({ path, bookmark });
	while (entries.size() > kMaxRemembered)
		entries.removeLast();
	writeEntries(kRemembered, entries);
	started().insert(path);
}

/** The folder asked for, with the message; whether the user gave one. */
bool askFor(QWidget *parent, const QString &folder, const QString &message)
{
	const QString picked = normalized(askFolder(parent, folder, message));
	qCDebug(lcSandbox) << "asked for" << folder << "->" << picked;
	if (picked.isEmpty())
		return false;
	allowFolder(picked);
	return true;
}

} // namespace

bool inAppSandbox()
{
	if (backendForTest())
		return true;
#ifdef Q_OS_MACOS
	static const bool sandboxed = qEnvironmentVariableIsSet("APP_SANDBOX_CONTAINER_ID");
	return sandboxed;
#else
	return false;
#endif
}

bool resumeAccess(const QString &path)
{
	if (!inAppSandbox())
		return true;
	const QString target = normalized(path);
	if (target.isEmpty())
		return true;
	holdThroughQt(target);
	if (readable(target))
		return true;
	return startKept(target);
}

bool ensureAccess(QWidget *parent, const QStringList &paths)
{
	if (!inAppSandbox())
		return true;
	for (const QString &path : paths)
	{
		const QString target = normalized(path);
		// one not there is for the comparison to say so
		if (target.isEmpty() || !QFileInfo::exists(target) || ownPath(target))
			continue;
		holdThroughQt(target);
		const bool reachable = readable(target);
		qCDebug(lcSandbox) << "ensure" << path << "as" << target << "readable" << reachable
			<< "kept" << kept(target);
		if (reachable || resumeAccess(target))
		{
			if (!kept(target))
				remember(target);
			continue;
		}
		const QFileInfo info(target);
		const QString folder = info.isDir() ? target : info.absolutePath();
		const QString message = info.isDir()
			? QCoreApplication::translate("SandboxAccess",
				"LibreMerge needs your permission to open the folder:\n%1\n\n"
				"Click Allow to let it open this folder, or pick a folder above it.")
				.arg(QDir::toNativeSeparators(target))
			: QCoreApplication::translate("SandboxAccess",
				"LibreMerge needs your permission to open:\n%1\n\n"
				"Click Allow to let it open the folder shown, or pick a folder above it.")
				.arg(QDir::toNativeSeparators(target));
		if (!askFor(parent, folder, message))
			return false;
		if (!readable(target))
		{
			showError(parent, QCoreApplication::translate("SandboxAccess",
				"The folder picked does not hold:\n%1")
				.arg(QDir::toNativeSeparators(target)));
			return false;
		}
	}
	return true;
}

void holdAccess(const QString &path)
{
	if (inAppSandbox())
		holdThroughQt(normalized(path));
}

bool requestFolderAccess(QWidget *parent, const QString &folder, const QString &reason)
{
	if (!inAppSandbox())
		return false;
	const QString target = normalized(folder);
	if (target.isEmpty() || !askFor(parent, target, reason))
		return false;
	return writable(target);
}

QStringList allowedFolders()
{
	QStringList folders;
	for (const Entry &entry : readEntries(kAllowedFolders))
		folders.append(entry.path);
	return folders;
}

void startAllowedFolders()
{
	if (!inAppSandbox())
		return;
	for (const QString &folder : allowedFolders())
		if (!started().contains(folder))
			startKept(folder);
}

bool askToAllowFolder(QWidget *parent)
{
	if (!inAppSandbox())
		return false;
	return askFor(parent, userHome(), QCoreApplication::translate("SandboxAccess",
		"Pick a folder for LibreMerge to open, with the files and folders in it."));
}

bool allowFolder(const QString &folder)
{
	if (!inAppSandbox())
		return false;
	const QString target = normalized(folder);
	holdThroughQt(target);
	const QByteArray bookmark = target.isEmpty() ? QByteArray() : bookmarkOf(target);
	if (bookmark.isEmpty())
		return false;
	QList<Entry> entries = readEntries(kAllowedFolders);
	entries.removeIf([&target](const Entry &entry) { return entry.path == target; });
	entries.append({ target, bookmark });
	writeEntries(kAllowedFolders, entries);
	started().insert(target);
	return true;
}

void forgetFolder(const QString &folder)
{
	const QString target = normalized(folder);
	QList<Entry> folders = readEntries(kAllowedFolders);
	QList<Entry> remembered = readEntries(kRemembered);
	folders.removeIf([&target](const Entry &entry) {
		if (entry.path != target)
			return false;
		stopAccess(entry.path);
		return true;
	});
	remembered.removeIf([&target](const Entry &entry) {
		if (!covers(target, entry.path))
			return false;
		stopAccess(entry.path);
		return true;
	});
	writeEntries(kAllowedFolders, folders);
	writeEntries(kRemembered, remembered);
	releaseHeld(target);
}

void forgetRememberedPaths()
{
	for (const Entry &entry : readEntries(kRemembered))
		stopAccess(entry.path);
	writeEntries(kRemembered, {});
}

void setSandboxForTest(std::optional<SandboxBackend> backend)
{
	backendForTest() = std::move(backend);
	started().clear();
}

QStringList rememberedPathsForTest()
{
	QStringList paths;
	for (const Entry &entry : readEntries(kRemembered))
		paths.append(entry.path);
	return paths;
}

} // namespace lm
