// SPDX-License-Identifier: GPL-3.0-or-later
#include "ShellMenus.h"

#include "DesktopIntegration.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <utility>

namespace lm
{
namespace
{
// WinMergeContextMenu's MaxFileCount
constexpr int kMaxItems = 3;
// marks the files LibreMerge wrote, as the desktop integration's
const QString kMarkerKey = QStringLiteral("X-LibreMerge-Launcher");
// a copy of the installed desktop entry that carries the tasks
const QString kTasksMarkerKey = QStringLiteral("X-LibreMerge-UserTasks");

QString dolphinFolder(const QString &dataHome)
{
	return dataHome + QStringLiteral("/kio/servicemenus");
}

QString legacyServiceMenu(const QString &dataHome)
{
	return dolphinFolder(dataHome) + QStringLiteral("/libremerge.desktop");
}

QString nemoFolder(const QString &dataHome)
{
	return dataHome + QStringLiteral("/nemo/actions");
}

QString nautilusExtension(const QString &dataHome)
{
	return dataHome + QStringLiteral("/nautilus-python/extensions/libremerge.py");
}

QString statePath(const QString &dataHome)
{
	return dataHome + QStringLiteral("/libremerge/shell-menu.json");
}

QString applicationsEntry(const QString &dataHome)
{
	return dataHome + QStringLiteral("/applications/libremerge.desktop");
}

QByteArray readAll(const QString &path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString &path, const QByteArray &bytes, QFileDevice::Permissions permissions,
	QStringList *written, QString *error)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
	{
		if (error != nullptr)
			*error = QStringLiteral("cannot write %1: %2").arg(path, file.errorString());
		return false;
	}
	QFile::setPermissions(path, permissions);
	if (written != nullptr)
		written->append(path);
	return true;
}

bool removeFile(const QString &path, QStringList *removed, QString *error)
{
	if (!QFileInfo::exists(path))
		return true;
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

/** The files of LibreMerge's menus in the data folder, the state's last. */
QStringList menuFiles(const QString &dataHome)
{
	QStringList files;
	const QDir dolphin(dolphinFolder(dataHome));
	for (const QString &name : dolphin.entryList({ QStringLiteral("libremerge-shell-*.desktop") }, QDir::Files))
		files.append(dolphin.filePath(name));
	const QDir nemo(nemoFolder(dataHome));
	for (const QString &name : nemo.entryList({ QStringLiteral("libremerge-*.nemo_action") }, QDir::Files))
		files.append(nemo.filePath(name));
	files.append(nautilusExtension(dataHome));
	files.append(statePath(dataHome));
	return files;
}

/** A value of a desktop entry (Dolphin, the applications menu): the
    Exec quoting of the spec, its backslashes escaped once more. */
QString desktopExec(const QString &launcher, const QStringList &arguments)
{
	QStringList words{ quoteDesktopExecArgument(launcher) };
	words.append(arguments);
	return words.join(QLatin1Char(' '));
}

/** Nemo's Exec, which it splits as a shell would: the launcher in single
    quotes, the key file's backslashes escaped. */
QString nemoExec(const QString &launcher, const QStringList &arguments)
{
	QString quoted = QLatin1Char('\'') + QString(launcher).replace(QLatin1String("'"),
		QLatin1String("'\\''")) + QLatin1Char('\'');
	quoted.replace(QLatin1String("\\"), QLatin1String("\\\\"));
	QStringList words{ quoted };
	words.append(arguments);
	return words.join(QLatin1Char(' '));
}

/** GTK's mnemonics: "_" in place of "&", a "_" of the text doubled. */
QString gtkLabel(QString text)
{
	text.replace(QLatin1Char('_'), QLatin1String("__"));
	text.replace(QLatin1String("&&"), QString(QChar(0x1)));
	text.replace(QLatin1Char('&'), QLatin1Char('_'));
	text.replace(QChar(0x1), QLatin1Char('&'));
	return text;
}

/** One line of a key file: newlines and the like as its escapes. */
QString keyFileValue(QString text)
{
	text.replace(QLatin1String("\\"), QLatin1String("\\\\"));
	text.replace(QLatin1Char('\n'), QLatin1String("\\n"));
	text.replace(QLatin1Char('\t'), QLatin1String("\\t"));
	text.replace(QLatin1Char('\r'), QLatin1String("\\r"));
	return text;
}

/** The menu for that many items selected; Compare As comes, and is
    left to the file manager to show for files only. */
QList<ShellMenuItem> menuFor(unsigned flags, int count)
{
	const ShellMenuState state = shellMenuState(flags, count,
		shellSelection(0), shellSelection(1));
	return shellMenuItems(state, flags, count, false);
}

bool sameCommands(const QList<ShellMenuItem> &a, const QList<ShellMenuItem> &b)
{
	if (a.size() != b.size())
		return false;
	for (int i = 0; i < a.size(); ++i)
		if (a.at(i).command != b.at(i).command || a.at(i).text != b.at(i).text)
			return false;
	return true;
}

/** Dolphin's service menu for the items of one range of counts, files
    only or any item. KIO runs a service menu outside the system folders
    only when it is executable (KDesktopFile::isAuthorizedDesktopFile);
    TopLevel keeps more than three of them out of an Actions submenu. */
QByteArray dolphinMenu(const QList<ShellMenuItem> &items, int min, int max, bool filesOnly,
	const QString &launcher)
{
	QStringList ids;
	for (const ShellMenuItem &item : items)
		ids.append(QStringLiteral("libremerge-") + shellCommandName(item.command));
	QStringList lines = {
		QStringLiteral("[Desktop Entry]"),
		QStringLiteral("Type=Service"),
		QStringLiteral("X-KDE-ServiceTypes=KonqPopupMenu/Plugin"),
		filesOnly ? QStringLiteral("MimeType=all/allfiles;") : QStringLiteral("MimeType=all/all;"),
		QStringLiteral("X-KDE-MinNumberOfUrls=%1").arg(min),
		QStringLiteral("X-KDE-MaxNumberOfUrls=%1").arg(max),
		QStringLiteral("X-KDE-Priority=TopLevel"),
		QStringLiteral("Actions=") + ids.join(QLatin1Char(';')) + QLatin1Char(';'),
		kMarkerKey + QLatin1Char('=') + keyFileValue(launcher),
	};
	for (int i = 0; i < items.size(); ++i)
	{
		lines.append(QString());
		lines.append(QStringLiteral("[Desktop Action %1]").arg(ids.at(i)));
		// KIO shows an "&" as it is
		lines.append(QStringLiteral("Name=") + keyFileValue(plainLabel(items.at(i).text)));
		lines.append(QStringLiteral("Icon=libremerge"));
		lines.append(QStringLiteral("Exec=") + desktopExec(launcher,
			{ QStringLiteral("--shell-menu"), shellCommandName(items.at(i).command),
				QStringLiteral("%F") }));
	}
	return (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
}

/** Nemo's action for one item at one count of items selected; gone
    from the menu while the launcher is (LibreMerge uninstalled, the
    AppImage moved). */
QByteArray nemoAction(const ShellMenuItem &item, int count, const QString &launcher)
{
	const QStringList lines = {
		QStringLiteral("[Nemo Action]"),
		QStringLiteral("Name=") + keyFileValue(gtkLabel(item.text)),
		QStringLiteral("Comment=LibreMerge"),
		QStringLiteral("Exec=") + nemoExec(launcher, { QStringLiteral("--shell-menu"),
			shellCommandName(item.command), QStringLiteral("%F") }),
		QStringLiteral("Icon-Name=libremerge"),
		count == 1 ? QStringLiteral("Selection=s") : QStringLiteral("Selection=%1").arg(count),
		item.command == ShellCommand::CompareAs ? QStringLiteral("Extensions=nodirs;")
			: QStringLiteral("Extensions=any;"),
		QStringLiteral("Dependencies=") + keyFileValue(launcher).replace(QLatin1Char(';'),
			QLatin1String("\\;")) + QLatin1Char(';'),
		kMarkerKey + QLatin1Char('=') + keyFileValue(launcher),
	};
	return (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
}

// the Nautilus extension: what LibreMerge wrote for the number of items
// selected, read at each click; Compare As for a file only, as upstream
// decides by the first item; more than three items show it disabled
const char kNautilusExtension[] = R"PY(# LibreMerge's menu in Nautilus, as WinMerge's in the Explorer.
# Written by LibreMerge (Options > Shell Integration), which removes it
# on Unregister; the menus it shows are in the file named below.
import json
import os
import re
import subprocess

import gi

try:
    gi.require_version("Nautilus", "4.0")
except ValueError:
    gi.require_version("Nautilus", "3.0")
from gi.repository import GObject, Nautilus

STATE = @STATE@


def _label(text):
    text = re.sub(r" *\(&[A-Za-z0-9.]\)", "", text.replace("&&", "\0"))
    return text.replace("&", "").replace("\0", "&")


class LibreMergeMenu(GObject.GObject, Nautilus.MenuProvider):
    def get_file_items(self, *args):
        files = args[-1]
        try:
            with open(STATE, encoding="utf-8") as f:
                state = json.load(f)
        except (OSError, ValueError):
            return []
        launcher = state.get("launcher", "")
        paths = [f.get_location().get_path() for f in files]
        if not paths or None in paths or not os.path.exists(launcher):
            return []
        key = str(len(paths)) if len(paths) <= 3 else "more"
        first_is_dir = os.path.isdir(paths[0])
        items = []
        for entry in state.get("menus", {}).get(key, []):
            if entry.get("filesOnly") and first_is_dir:
                continue
            item = Nautilus.MenuItem(
                name="LibreMerge::" + entry["command"],
                label=_label(entry["label"]),
                sensitive=len(paths) <= 3,
            )
            item.connect("activate", self._run, launcher, entry["command"], paths)
            items.append(item)
        return items

    def _run(self, _item, launcher, command, paths):
        subprocess.Popen([launcher, "--shell-menu", command] + paths)
)PY";

} // namespace

QString plainLabel(QString text)
{
	text.replace(QLatin1String("&&"), QString(QChar(0x1)));
	// Qt omits the whole parenthesized mnemonic in labels such as 文件(&F).
	static const QRegularExpression suffix(QStringLiteral(R"([ ]*\(&[A-Za-z0-9.]\))"));
	text.remove(suffix);
	text.remove(QLatin1Char('&'));
	text.replace(QChar(0x1), QLatin1Char('&'));
	return text;
}

QString shellCommandName(ShellCommand command)
{
	switch (command)
	{
	case ShellCommand::Compare: return QStringLiteral("compare");
	case ShellCommand::CompareEllipsis: return QStringLiteral("compare-ellipsis");
	case ShellCommand::CompareAs: return QStringLiteral("compare-as");
	case ShellCommand::SelectLeft: return QStringLiteral("select-left");
	case ShellCommand::SelectMiddle: return QStringLiteral("select-middle");
	case ShellCommand::ReselectLeft: return QStringLiteral("reselect-left");
	}
	return QString();
}

bool shellCommandFromName(const QString &name, ShellCommand *command)
{
	for (const ShellCommand candidate : { ShellCommand::Compare, ShellCommand::CompareEllipsis,
			ShellCommand::CompareAs, ShellCommand::SelectLeft, ShellCommand::SelectMiddle,
			ShellCommand::ReselectLeft })
	{
		if (shellCommandName(candidate) == name)
		{
			*command = candidate;
			return true;
		}
	}
	return false;
}

bool shellMenusWritten(const QString &dataHome)
{
	return QFileInfo::exists(statePath(dataHome));
}

QString shellMenusLauncher(const QString &dataHome)
{
	return QJsonDocument::fromJson(readAll(statePath(dataHome))).object()
		.value(QStringLiteral("launcher")).toString();
}

bool legacyServiceMenuWritten(const QString &dataHome)
{
	return QString::fromUtf8(readAll(legacyServiceMenu(dataHome)))
		.contains(kMarkerKey + QLatin1Char('='));
}

bool writeShellMenus(const QString &dataHome, const QString &launcher, unsigned flags,
	QStringList *written, QString *error)
{
	const QFileDevice::Permissions readable = QFileDevice::ReadOwner | QFileDevice::WriteOwner
		| QFileDevice::ReadGroup | QFileDevice::ReadOther;
	const QFileDevice::Permissions executable = readable | QFileDevice::ExeOwner
		| QFileDevice::ExeGroup | QFileDevice::ExeOther;
	// the files of this state, in the order they are written
	QList<std::pair<QString, std::pair<QByteArray, QFileDevice::Permissions>>> files;
	const auto add = [&files](const QString &path, const QByteArray &bytes,
		QFileDevice::Permissions permissions) {
		files.append({ path, { bytes, permissions } });
	};
	const auto entry = [](const ShellMenuItem &item) {
		return QJsonObject{
			{ QStringLiteral("command"), shellCommandName(item.command) },
			{ QStringLiteral("label"), item.text },
			{ QStringLiteral("filesOnly"), item.command == ShellCommand::CompareAs },
		};
	};

	QJsonObject menus;
	// Dolphin: one file per range of counts with the same items, the
	// items for files only apart (its limits and types go by file)
	int rangeStart = 1;
	QList<ShellMenuItem> range = menuFor(flags, 1);
	const auto addRange = [&](int last) {
		QList<ShellMenuItem> any;
		QList<ShellMenuItem> filesOnly;
		for (const ShellMenuItem &item : range)
			(item.command == ShellCommand::CompareAs ? filesOnly : any).append(item);
		const QString base = dolphinFolder(dataHome)
			+ QStringLiteral("/libremerge-shell-%1-%2").arg(rangeStart).arg(last);
		if (!any.isEmpty())
			add(base + QStringLiteral(".desktop"),
				dolphinMenu(any, rangeStart, last, false, launcher), executable);
		if (!filesOnly.isEmpty())
			add(base + QStringLiteral("-files.desktop"),
				dolphinMenu(filesOnly, rangeStart, last, true, launcher), executable);
	};
	for (int count = 1; count <= kMaxItems; ++count)
	{
		const QList<ShellMenuItem> items = menuFor(flags, count);
		QJsonArray entries;
		for (int i = 0; i < items.size(); ++i)
		{
			entries.append(entry(items.at(i)));
			// Nemo: one action per item and count, in the menu's order
			// by their names
			add(nemoFolder(dataHome) + QStringLiteral("/libremerge-%1-%2-%3.nemo_action")
					.arg(count).arg(i + 1, 2, 10, QLatin1Char('0'))
					.arg(shellCommandName(items.at(i).command)),
				nemoAction(items.at(i), count, launcher), readable);
		}
		menus.insert(QString::number(count), entries);
		if (count > 1 && !sameCommands(items, range))
		{
			addRange(count - 1);
			rangeStart = count;
			range = items;
		}
	}
	addRange(kMaxItems);
	// more than three: Nautilus shows them disabled, as upstream
	QJsonArray more;
	for (const ShellMenuItem &item : menuFor(flags, kMaxItems + 1))
		more.append(entry(item));
	menus.insert(QStringLiteral("more"), more);

	// Nautilus: the extension, which reads the state at each click
	const QString state = statePath(dataHome);
	QByteArray extension(kNautilusExtension);
	const QByteArray stateLiteral = QJsonDocument(QJsonArray{ state }).toJson(QJsonDocument::Compact);
	extension.replace("@STATE@", stateLiteral.mid(1, stateLiteral.size() - 2));
	add(nautilusExtension(dataHome), extension, readable);
	// last, as it marks the menus written
	const QJsonObject root{
		{ QStringLiteral("launcher"), launcher },
		{ QStringLiteral("menus"), menus },
	};
	add(state, QJsonDocument(root).toJson(QJsonDocument::Indented), readable);

	// the last state's files that this one has not go, the others are
	// written where they changed: the menu is never without its items
	QStringList paths;
	for (const auto &file : files)
		paths.append(file.first);
	for (const QString &path : menuFiles(dataHome))
		if (!paths.contains(path) && !removeFile(path, nullptr, error))
			return false;
	if (legacyServiceMenuWritten(dataHome) && !removeFile(legacyServiceMenu(dataHome), nullptr, error))
		return false;
	for (const auto &file : files)
	{
		const QFileInfo info(file.first);
		// QFile::permissions adds the bits of the user running it
		const QFileDevice::Permissions bits = QFileDevice::ReadOwner | QFileDevice::WriteOwner
			| QFileDevice::ExeOwner | QFileDevice::ReadGroup | QFileDevice::ExeGroup
			| QFileDevice::ReadOther | QFileDevice::ExeOther;
		if (info.isFile() && readAll(file.first) == file.second.first
			&& (QFile::permissions(file.first) & bits) == (file.second.second & bits))
			continue;
		if (!writeFile(file.first, file.second.first, file.second.second, written, error))
			return false;
	}
	return true;
}

bool removeShellMenus(const QString &dataHome, QStringList *removed, QString *error)
{
	for (const QString &path : menuFiles(dataHome))
		if (!removeFile(path, removed, error))
			return false;
	// what Python compiled of the extension as Nautilus loaded it
	QDir cache(QFileInfo(nautilusExtension(dataHome)).absolutePath() + QStringLiteral("/__pycache__"));
	for (const QString &name : cache.entryList({ QStringLiteral("libremerge.*.pyc") }, QDir::Files))
		if (!removeFile(cache.filePath(name), removed, error))
			return false;
	if (cache.exists() && cache.isEmpty())
		cache.rmdir(cache.absolutePath());
	if (legacyServiceMenuWritten(dataHome))
		return removeFile(legacyServiceMenu(dataHome), removed, error);
	return true;
}

bool applyLauncherTasks(const QString &dataHome, const QString &launcher,
	const QList<UserTask> &tasks, bool mayCopy, QString *error)
{
	const QString target = applicationsEntry(dataHome);
	const QString current = QString::fromUtf8(readAll(target));
	QString base;
	bool copy = false;
	if (current.contains(kMarkerKey + QLatin1Char('=')))
	{
		// the entry of the AppImage's desktop integration, when it
		// launches this one
		if (!current.split(QLatin1Char('\n')).contains(kMarkerKey + QLatin1Char('=') + launcher))
			return true;
		base = current;
	}
	else if (!mayCopy)
		return true;
	else if (current.isEmpty() || current.contains(kTasksMarkerKey + QLatin1Char('=')))
	{
		// a copy of the installed entry, or none yet
		if (tasks.isEmpty())
			return removeFile(target, nullptr, error);
		for (const QString &path : QStandardPaths::locateAll(
				QStandardPaths::GenericDataLocation, QStringLiteral("applications/libremerge.desktop")))
		{
			if (QFileInfo(path).absoluteFilePath() != QFileInfo(target).absoluteFilePath())
			{
				base = QString::fromUtf8(readAll(path));
				break;
			}
		}
		if (base.isEmpty())
			return true;
		copy = true;
	}
	else
		// an entry of somebody else's: left alone
		return true;

	// the entry without the actions it had, then the tasks'
	QStringList lines;
	bool inMain = false;
	bool skipping = false;
	int mainEnd = -1;
	for (const QString &line : base.split(QLatin1Char('\n')))
	{
		if (line.startsWith(QLatin1Char('[')))
		{
			skipping = line.startsWith(QLatin1String("[Desktop Action "));
			if (inMain)
				mainEnd = lines.size();
			inMain = line == QLatin1String("[Desktop Entry]");
		}
		if (skipping || (inMain && (line.startsWith(QLatin1String("Actions="))
				|| line.startsWith(kTasksMarkerKey + QLatin1Char('='))
				|| (copy && line.startsWith(QLatin1String("TryExec="))))))
			continue;
		lines.append(line);
	}
	if (inMain)
		mainEnd = lines.size();
	while (mainEnd > 0 && lines.at(mainEnd - 1).trimmed().isEmpty())
		--mainEnd;
	QStringList added;
	if (!tasks.isEmpty())
	{
		QStringList ids;
		for (const UserTask &task : tasks)
			ids.append(QStringLiteral("LibreMerge%1").arg(task.flag, 4, 16, QLatin1Char('0')));
		added.append(QStringLiteral("Actions=") + ids.join(QLatin1Char(';')) + QLatin1Char(';'));
	}
	if (copy)
	{
		// hidden with the program gone, the package removed
		added.append(QStringLiteral("TryExec=") + keyFileValue(launcher));
		added.append(kTasksMarkerKey + QStringLiteral("=true"));
	}
	for (int i = 0; i < added.size(); ++i)
		lines.insert(mainEnd + i, added.at(i));
	while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
		lines.removeLast();
	for (const UserTask &task : tasks)
	{
		lines.append(QString());
		lines.append(QStringLiteral("[Desktop Action LibreMerge%1]").arg(task.flag, 4, 16, QLatin1Char('0')));
		lines.append(QStringLiteral("Name=") + keyFileValue(task.text));
		lines.append(QStringLiteral("Exec=") + desktopExec(launcher, task.arguments));
	}
	const QByteArray bytes = (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
	if (bytes == current.toUtf8())
		return true;
	return writeFile(target, bytes, QFileDevice::ReadOwner | QFileDevice::WriteOwner
		| QFileDevice::ReadGroup | QFileDevice::ReadOther, nullptr, error);
}

} // namespace lm
