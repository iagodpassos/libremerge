// SPDX-License-Identifier: GPL-3.0-or-later
#include "DesktopIntegration.h"

#include "ShellIntegration.h"
#include "ShellMenus.h"

#include <cstdio>
#include <cstring>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTranslator>

namespace
{

const char kInstallFlag[] = "--install-desktop-integration";
const char kRemoveFlag[] = "--remove-desktop-integration";
const char kDataHomePrefix[] = "--data-home=";
// marks the entries LibreMerge wrote, so removal leaves others alone
const QString kMarkerKey = QStringLiteral("X-LibreMerge-Launcher");
const int kIconSizes[] = { 16, 32, 64, 128, 256, 512 };

QString desktopFilePath(const QString &dataHome)
{
	return dataHome + QStringLiteral("/applications/libremerge.desktop");
}

QString iconPath(const QString &dataHome, int size)
{
	return dataHome + QStringLiteral("/icons/hicolor/%1x%1/apps/libremerge.png")
		.arg(size);
}

QString bundledIcon(int size)
{
	return QStringLiteral(":/desktop/icons/libremerge-%1.png").arg(size);
}

QByteArray readAll(const QString &path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/** A bundled entry with its Exec lines pointed at the launcher, TryExec
    and the marker added to [Desktop Entry]. */
bool writeEntry(const QString &resource, const QString &target,
	const QString &launcher, bool tryExec, QFileDevice::Permissions permissions,
	QStringList *written, QString *error)
{
	const QString entry = QString::fromUtf8(readAll(resource));
	if (entry.isEmpty())
	{
		if (error != nullptr)
			*error = QStringLiteral("the bundled %1 is missing").arg(resource);
		return false;
	}
	QStringList lines;
	bool inMainGroup = false;
	const auto closeMainGroup = [&]() {
		if (!inMainGroup)
			return;
		while (!lines.isEmpty() && lines.last().isEmpty())
			lines.removeLast();
		if (tryExec)
			lines.append(QStringLiteral("TryExec=%1").arg(launcher));
		lines.append(kMarkerKey + QLatin1Char('=') + launcher);
		inMainGroup = false;
	};
	for (const QString &line : entry.split(QLatin1Char('\n')))
	{
		if (line.startsWith(QLatin1Char('[')))
		{
			if (inMainGroup)
			{
				closeMainGroup();
				lines.append(QString());
			}
			inMainGroup = line == QLatin1String("[Desktop Entry]");
		}
		if (line.startsWith(QLatin1String("Exec=")))
			lines.append(QStringLiteral("Exec=%1 %F").arg(lm::quoteDesktopExecArgument(launcher)));
		else if (!line.startsWith(QLatin1String("TryExec=")))
			lines.append(line);
	}
	closeMainGroup();
	while (!lines.isEmpty() && lines.last().isEmpty())
		lines.removeLast();

	QDir().mkpath(QFileInfo(target).absolutePath());
	QFile out(target);
	if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
	{
		if (error != nullptr)
			*error = QStringLiteral("cannot write %1: %2").arg(target, out.errorString());
		return false;
	}
	out.write((lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
	out.close();
	QFile::setPermissions(target, permissions);
	if (written != nullptr)
		written->append(target);
	return true;
}

/** Remove an entry when LibreMerge wrote it; false (and left in place)
    when it lacks the marker. */
bool removeEntry(const QString &path, QStringList *removed, QString *error)
{
	if (!QFileInfo(path).isFile())
		return true;
	if (!QString::fromUtf8(readAll(path)).contains(kMarkerKey + QLatin1Char('=')))
	{
		if (error != nullptr)
			*error = QStringLiteral("%1 was not written by LibreMerge; left in place")
				.arg(path);
		return false;
	}
	if (!QFile::remove(path))
	{
		if (error != nullptr)
			*error = QStringLiteral("cannot remove %1").arg(path);
		return false;
	}
	if (removed != nullptr)
		removed->append(path);
	return true;
}

/** Refresh the menu and icon caches when the tools are around; desktops
    that watch the directories pick the changes up without them. */
void refreshCaches(const QString &dataHome)
{
	const QString updateDb =
		QStandardPaths::findExecutable(QStringLiteral("update-desktop-database"));
	if (!updateDb.isEmpty())
		QProcess::execute(updateDb, { dataHome + QStringLiteral("/applications") });
	const QString iconCache =
		QStandardPaths::findExecutable(QStringLiteral("gtk-update-icon-cache"));
	const QString hicolor = dataHome + QStringLiteral("/icons/hicolor");
	if (!iconCache.isEmpty() && QFileInfo(hicolor).isDir())
		QProcess::execute(iconCache,
			{ QStringLiteral("-f"), QStringLiteral("-t"), QStringLiteral("-q"), hicolor });
}

} // namespace

namespace lm
{

QString quoteDesktopExecArgument(const QString &path)
{
	QString escaped;
	for (const QChar c : path)
	{
		if (c == QLatin1Char('"') || c == QLatin1Char('`')
			|| c == QLatin1Char('$') || c == QLatin1Char('\\'))
			escaped += QLatin1Char('\\');
		escaped += c;
	}
	// the desktop file format escapes backslashes once more in values
	escaped.replace(QLatin1String("\\"), QLatin1String("\\\\"));
	return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QString desktopDataHome()
{
	const QString xdg = qEnvironmentVariable("XDG_DATA_HOME");
	if (!xdg.isEmpty() && QDir::isAbsolutePath(xdg))
		return QDir::cleanPath(xdg);
	return QDir::homePath() + QStringLiteral("/.local/share");
}

QString desktopLauncher()
{
	// the AppImage runtime exports the path of the .AppImage file; the
	// running binary is a throwaway mount (or extraction) of it
	const QString appImage = qEnvironmentVariable("APPIMAGE");
	if (!appImage.isEmpty() && QFileInfo(appImage).isFile())
		return QFileInfo(appImage).absoluteFilePath();
	return QCoreApplication::applicationFilePath();
}

bool installDesktopIntegration(const QString &dataHome, const QString &launcher,
	QStringList *written, QString *error)
{
	const QFileDevice::Permissions readable = QFileDevice::ReadOwner
		| QFileDevice::WriteOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther;
	// same entry as the distribution packages, pointed at this launcher
	if (!writeEntry(QStringLiteral(":/desktop/libremerge.desktop"),
			desktopFilePath(dataHome), launcher, true, readable, written, error))
		return false;

	for (const int size : kIconSizes)
	{
		const QString target = iconPath(dataHome, size);
		QDir().mkpath(QFileInfo(target).absolutePath());
		QFile::remove(target);
		if (!QFile::copy(bundledIcon(size), target))
		{
			if (error != nullptr)
				*error = QStringLiteral("cannot write %1").arg(target);
			return false;
		}
		// resource copies come out read-only
		QFile::setPermissions(target, readable);
		if (written != nullptr)
			written->append(target);
	}

	// the file managers' context menu, registered as WinMerge's installer
	// does: as Options > Shell Integration has it, or else the simple
	// menu (Dolphin's "Compare with LibreMerge" of before 1.8 goes); none
	// where the desktop's file manager has no menu of LibreMerge's
	if (!lm::fileManagerWithoutMenu().isEmpty())
	{
		refreshCaches(dataHome);
		return true;
	}
	QSettings settings;
	const unsigned flags = settings.contains(QStringLiteral("ContextMenuEnabled"))
		? lm::contextMenuFlags() : unsigned(lm::ContextMenuOn);
	const bool ok = lm::writeShellMenus(dataHome, launcher, flags, written, error);
	refreshCaches(dataHome);
	return ok;
}

bool removeDesktopIntegration(const QString &dataHome, QStringList *removed,
	QString *error)
{
	if (!removeEntry(desktopFilePath(dataHome), removed, error)
		|| !lm::removeShellMenus(dataHome, removed, error))
		return false;
	for (const int size : kIconSizes)
	{
		// only icons identical to LibreMerge's own
		const QString target = iconPath(dataHome, size);
		if (QFileInfo(target).isFile() && readAll(target) == readAll(bundledIcon(size))
			&& QFile::remove(target) && removed != nullptr)
			removed->append(target);
	}
	refreshCaches(dataHome);
	return true;
}

int runDesktopIntegrationCommand(int argc, char *argv[])
{
	bool install = false;
	bool remove = false;
	const char *dataHomeArg = nullptr;
	for (int i = 1; i < argc; ++i)
	{
		install = install || std::strcmp(argv[i], kInstallFlag) == 0;
		remove = remove || std::strcmp(argv[i], kRemoveFlag) == 0;
		if (std::strncmp(argv[i], kDataHomePrefix, std::strlen(kDataHomePrefix)) == 0)
			dataHomeArg = argv[i] + std::strlen(kDataHomePrefix);
	}
	if (!install && !remove)
		return -1;
	if (install && remove)
	{
		std::fprintf(stderr, "LibreMerge: use only one of %s and %s\n",
			kInstallFlag, kRemoveFlag);
		return 2;
	}
#ifndef Q_OS_LINUX
	std::fprintf(stderr,
		"LibreMerge: desktop integration applies to the Linux AppImage only\n");
	return 1;
#else
	// no GUI: this runs from package-manager hooks, often without a display
	QCoreApplication app(argc, argv);
	QCoreApplication::setApplicationName(QStringLiteral("LibreMerge"));
	QCoreApplication::setOrganizationName(QStringLiteral("LibreMerge"));
	// the menu in the language LibreMerge shows, picked as main() does
	const QString forced = qEnvironmentVariable("LIBREMERGE_LANGUAGE");
	const QString language = !forced.isEmpty() ? forced
		: QSettings().value(QStringLiteral("Appearance/Language")).toString();
	QTranslator translator;
	if (translator.load(language.isEmpty() ? QLocale() : QLocale(language),
			QStringLiteral("libremerge"), QStringLiteral("_"), QStringLiteral(":/i18n")))
		app.installTranslator(&translator);
	QStringList paths;
	QString error;
	// --data-home=<dir> overrides the XDG location; relative to the working
	// directory, so a sandboxed caller with a stand-in $HOME (Homebrew's
	// install steps) can point at the real ~/.local/share through chdir
	const QString dataHome = dataHomeArg != nullptr
		? QDir::cleanPath(QDir::current().absoluteFilePath(
			QString::fromLocal8Bit(dataHomeArg)))
		: desktopDataHome();
	const bool ok = install
		? installDesktopIntegration(dataHome, desktopLauncher(), &paths, &error)
		: removeDesktopIntegration(dataHome, &paths, &error);
	for (const QString &path : paths)
		std::printf("%s %s\n", install ? "wrote" : "removed", qPrintable(path));
	if (!ok)
	{
		std::fprintf(stderr, "LibreMerge: %s\n", qPrintable(error));
		return 1;
	}
	if (install)
		std::printf("LibreMerge is in the applications menu and the context menu of"
			" Dolphin, Nemo and Nautilus, launching %s\n",
			qPrintable(desktopLauncher()));
	return 0;
#endif
}

} // namespace lm
