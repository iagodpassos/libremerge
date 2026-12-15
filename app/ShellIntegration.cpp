// SPDX-License-Identifier: GPL-3.0-or-later
#include "ShellIntegration.h"

#include "DesktopIntegration.h"
#include "EngineOptions.h"
#include "FileFilterCombo.h"
#include "FileFilters.h"
#include "NewComparisonView.h"
#include "SandboxAccess.h"
#include "ShellMenus.h"
#include "PatchTool.h"
#include "FolderReportDialog.h"
#ifdef Q_OS_MACOS
#include "MacPlatform.h"
#endif

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QProcess>
#include <QSettings>
#include <QUrl>
#include <QUrlQuery>
#include <QWidget>


namespace lm
{
namespace
{
// upstream's registry values, beside its options
const QString kContextMenuEnabled = QStringLiteral("ContextMenuEnabled");
const QString kUserTasksFlags = QStringLiteral("UserTasksFlags");
const QString kSelections[2] = { QStringLiteral("FirstSelection"),
	QStringLiteral("SecondSelection") };
// WinMergeContextMenu's MaxFileCount
constexpr int kMaxItems = 3;

std::function<void(const QList<UserTask> &)> &userTasksApplier()
{
	static std::function<void(const QList<UserTask> &)> apply;
	return apply;
}

std::function<void(const QStringList &)> &shellRequestHandler()
{
	static std::function<void(const QStringList &)> handler;
	return handler;
}

std::function<bool()> &registeredForTest()
{
	static std::function<bool()> registered;
	return registered;
}

std::function<bool(bool)> &registerForTest()
{
	static std::function<bool(bool)> registerIt;
	return registerIt;
}

bool &testRun()
{
	static bool test = false;
	return test;
}

std::optional<bool> &availableForTest()
{
	static std::optional<bool> available;
	return available;
}

#ifdef Q_OS_LINUX
/** The program the menus run: the one that registered them, as WinMerge's
    registration keeps the path of the extension it registered, unless it
    is gone (an AppImage moved or replaced), and then this one. */
QString registeredLauncher(const QString &dataHome)
{
	const QString launcher = shellMenusLauncher(dataHome);
	return !launcher.isEmpty() && QFileInfo::exists(launcher) ? launcher : desktopLauncher();
}
#endif

#ifdef Q_OS_MACOS
// the Finder extension in LibreMerge's bundle (app/finder)
const QString kFinderExtension = QStringLiteral("org.libremerge.LibreMerge.FinderSync");

QString finderExtensionPath()
{
	return QDir(QCoreApplication::applicationDirPath())
		.absoluteFilePath(QStringLiteral("../PlugIns/LibreMergeFinder.appex"));
}

/** pluginkit, the system's tool for its extensions: whether it did it,
    with what it said. */
bool runPluginKit(const QStringList &arguments, QString *output)
{
	QProcess process;
	process.start(QStringLiteral("/usr/bin/pluginkit"), arguments);
	const bool finished = process.waitForFinished(10000);
	if (!finished)
		process.kill();
	*output = QString::fromUtf8(process.readAllStandardOutput()
		+ process.readAllStandardError()).trimmed();
	return finished && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

/** Whether the extension is in use: "+" before its line in pluginkit's
    list, as System Settings > Login Items & Extensions turns it on ("-"
    when turned off, a blank when never turned on, which leaves a Finder
    extension off). */
bool finderExtensionInUse()
{
	// the sandbox runs no pluginkit: the system says it
	if (inAppSandbox())
		return finderExtensionEnabled();
	QString output;
	if (!runPluginKit({ QStringLiteral("-m"), QStringLiteral("-i"), kFinderExtension }, &output))
		return false;
	const QStringList lines = output.split(QLatin1Char('\n'));
	for (const QString &line : lines)
		if (line.startsWith(QLatin1Char('+')))
			return true;
	return false;
}

/** The texts of the Finder menu's items in LibreMerge's language, for the
    extension to read: those of the advanced menu, the simple one's being
    the application's name. */
void writeFinderMenuTexts()
{
	QSettings settings;
	const unsigned all = ContextMenuOn | ContextMenuAdvanced | ContextMenuCompareAs;
	QList<ShellMenuItem> items = shellMenuItems(ShellMenuState::OneSelectionNoPrevious, all, 1, false);
	items.append(shellMenuItems(ShellMenuState::OneSelectionPrevious, all, 1, false));
	for (const ShellMenuItem &item : std::as_const(items))
	{
		const QString key = QStringLiteral("ShellMenu/") + shellCommandName(item.command);
		const QString text = plainLabel(item.text);
		if (settings.value(key).toString() != text)
			settings.setValue(key, text);
		// and where the Mac App Store edition's extension reads them
		setAppGroupValue(QStringLiteral("ShellMenu.") + shellCommandName(item.command), text);
	}
}
#endif

/** LibreMerge installed from a package or from source (cmake --install):
    its desktop entry beside it, which an AppImage and a build folder lack.
    On macOS, an application of an Applications folder, where the dmg and
    Homebrew put it, or of the place macOS runs a downloaded one from. */
bool installedHere()
{
#ifdef Q_OS_MACOS
	const QString bundle = QDir::cleanPath(QCoreApplication::applicationDirPath()
		+ QStringLiteral("/../.."));
	return bundle.startsWith(QStringLiteral("/Applications/"))
		|| bundle.startsWith(QDir::homePath() + QStringLiteral("/Applications/"))
		|| bundle.contains(QStringLiteral("/AppTranslocation/"));
#else
	if (!qEnvironmentVariableIsEmpty("APPIMAGE"))
		return false;
	const QDir bin(QCoreApplication::applicationDirPath());
	return bin.dirName() == QLatin1String("bin")
		&& QFileInfo::exists(bin.filePath(QStringLiteral("../share/applications/libremerge.desktop")));
#endif
}

void setShellSelection(int index, const QString &path)
{
	QSettings().setValue(kSelections[index], path);
}

QString text(const char *source)
{
	return QCoreApplication::translate("ShellIntegration", source);
}
} // namespace

unsigned contextMenuFlags()
{
	return QSettings().value(kContextMenuEnabled, 0).toUInt();
}

void setContextMenuFlags(unsigned flags)
{
	QSettings().setValue(kContextMenuEnabled, flags);
#ifdef Q_OS_MACOS
	setAppGroupValue(kContextMenuEnabled, flags);
#endif
	refreshShellMenus();
}

QList<UserTask> availableUserTasks()
{
	return {
		{ NewTextCompareTask, text(QT_TRANSLATE_NOOP("ShellIntegration", "New Text Compare")),
			{ QStringLiteral("-new"), QStringLiteral("-t"), QStringLiteral("text") } },
		{ ShowOptionsDialogTask, text(QT_TRANSLATE_NOOP("ShellIntegration", "Options")),
			{ QStringLiteral("-show-dialog"), QStringLiteral("options") } },
	};
}

QList<UserTask> userTasks(unsigned flags)
{
	QList<UserTask> tasks;
	for (const UserTask &task : availableUserTasks())
		if (flags & task.flag)
			tasks.append(task);
	return tasks;
}

unsigned userTasksFlags()
{
	return QSettings().value(kUserTasksFlags, 0).toUInt();
}

void setUserTasksFlags(unsigned flags)
{
	QSettings().setValue(kUserTasksFlags, flags);
	if (userTasksApplier())
		userTasksApplier()(userTasks(flags));
}

void setUserTasksApplier(std::function<void(const QList<UserTask> &)> apply)
{
	userTasksApplier() = std::move(apply);
	if (userTasksApplier())
		userTasksApplier()(userTasks(userTasksFlags()));
}

QString shellSelection(int index)
{
	return index == 0 || index == 1
		? QSettings().value(kSelections[index]).toString() : QString();
}

ShellMenuState shellMenuState(unsigned flags, int itemCount,
	const QString &first, const QString &second)
{
	if ((flags & ContextMenuOn) == 0)
		return ShellMenuState::Hidden;
	if ((flags & ContextMenuAdvanced) == 0)
		return ShellMenuState::Simple;
	if (itemCount == 1 && first.isEmpty())
		return ShellMenuState::OneSelectionNoPrevious;
	if (itemCount == 1 && second.isEmpty())
		return ShellMenuState::OneSelectionPrevious;
	if (itemCount == 1)
		return ShellMenuState::OneSelectionTwoPrevious;
	if (itemCount == 2)
		return ShellMenuState::TwoSelections;
	return ShellMenuState::ThreeSelections;
}

QList<ShellMenuItem> shellMenuItems(ShellMenuState state, unsigned flags,
	int itemCount, bool firstIsFolder)
{
	const bool enabled = itemCount <= kMaxItems;
	const bool compareAs = (flags & ContextMenuCompareAs) != 0 && !firstIsFolder;
	const auto item = [enabled](ShellCommand command, const char *source) {
		return ShellMenuItem{ command, text(source), enabled };
	};
	const ShellMenuItem compare = item(ShellCommand::Compare,
		QT_TRANSLATE_NOOP("ShellIntegration", "&Compare"));
	const ShellMenuItem compareAsItem = item(ShellCommand::CompareAs,
		QT_TRANSLATE_NOOP("ShellIntegration", "Compare &As"));
	const ShellMenuItem reselectLeft = item(ShellCommand::ReselectLeft,
		QT_TRANSLATE_NOOP("ShellIntegration", "Re-select &Left"));
	QList<ShellMenuItem> items;
	switch (state)
	{
	case ShellMenuState::Hidden:
		break;
	case ShellMenuState::Simple:
		// upstream's IDS_CONTEXT_MENU, the application's name
		items.append({ ShellCommand::Compare, QStringLiteral("Libre&Merge"), enabled });
		break;
	case ShellMenuState::OneSelectionNoPrevious:
		items.append(item(ShellCommand::SelectLeft,
			QT_TRANSLATE_NOOP("ShellIntegration", "Select &Left")));
		items.append(item(ShellCommand::CompareEllipsis,
			QT_TRANSLATE_NOOP("ShellIntegration", "Compare&...")));
		break;
	case ShellMenuState::OneSelectionPrevious:
		items.append(compare);
		if (compareAs)
			items.append(compareAsItem);
		items.append(item(ShellCommand::SelectMiddle,
			QT_TRANSLATE_NOOP("ShellIntegration", "Select &Middle")));
		items.append(reselectLeft);
		break;
	case ShellMenuState::OneSelectionTwoPrevious:
		items.append(compare);
		if (compareAs)
			items.append(compareAsItem);
		items.append(reselectLeft);
		break;
	case ShellMenuState::TwoSelections:
	case ShellMenuState::ThreeSelections:
		items.append(compare);
		if (compareAs)
			items.append(compareAsItem);
		break;
	}
	return items;
}

QStringList invokeShellCommand(ShellCommand command, const QStringList &items)
{
	if (items.isEmpty())
		return {};
	const QString first = shellSelection(0);
	const QString second = shellSelection(1);
	const ShellMenuState state = shellMenuState(contextMenuFlags(), items.size(), first, second);
	switch (command)
	{
	case ShellCommand::Compare:
	case ShellCommand::CompareAs:
		if (state == ShellMenuState::OneSelectionPrevious)
		{
			setShellSelection(0, QString());
			setShellSelection(1, QString());
			return { first, items.first() };
		}
		if (state == ShellMenuState::OneSelectionTwoPrevious)
		{
			setShellSelection(0, QString());
			setShellSelection(1, QString());
			return { first, second, items.first() };
		}
		return items;
	case ShellCommand::CompareEllipsis:
		return { items.first() };
	case ShellCommand::SelectLeft:
		setShellSelection(0, items.first());
		return {};
	case ShellCommand::SelectMiddle:
		setShellSelection(1, items.first());
		return {};
	case ShellCommand::ReselectLeft:
		setShellSelection(0, items.first());
		setShellSelection(1, QString());
		return {};
	}
	return {};
}

QStringList shellCompareArguments(ShellCommand command, const QStringList &items,
	bool alterSubfolders)
{
	QStringList arguments;
	// the subfolders by default, the modifier turning them the other way
	const bool byDefault = includeSubfolders();
	if (alterSubfolders != byDefault)
		arguments.append(QStringLiteral("-r"));
	else if (alterSubfolders)
		arguments.append(QStringLiteral("-r-"));
	arguments.append(items.mid(0, kMaxItems));
	if (command == ShellCommand::CompareAs)
		arguments.append(QStringLiteral("-show-compare-as-menu"));
	return arguments;
}

std::optional<CommandLine::WindowType> chooseCompareAsWindow()
{
	QMenu menu;
	menu.setObjectName(QStringLiteral("compareAsMenu"));
	std::optional<CommandLine::WindowType> chosen;
	for (const NewComparisonView::CompareAsChoice &choice : NewComparisonView::compareAsChoices())
	{
		QAction *action = menu.addAction(choice.text);
		action->setObjectName(choice.name);
		const CommandLine::WindowType type = choice.type;
		QObject::connect(action, &QAction::triggered, &menu, [&chosen, type]() { chosen = type; });
	}
	menu.exec(QCursor::pos());
	return chosen;
}

bool compareAsMenuAtMouse()
{
	return !QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}

bool shellExtensionAvailable()
{
	if (availableForTest())
		return *availableForTest();
	static const bool sandboxed = QFile::exists(QStringLiteral("/.flatpak-info"));
	return !sandboxed;
}

QString fileManagerWithoutMenu()
{
#ifdef Q_OS_LINUX
	// the session's desktops, as XDG_CURRENT_DESKTOP lists them
	const QStringList desktops = qEnvironmentVariable("XDG_CURRENT_DESKTOP")
		.split(QLatin1Char(':'), Qt::SkipEmptyParts);
	for (const QString &desktop : desktops)
	{
		if (desktop.compare(QLatin1String("XFCE"), Qt::CaseInsensitive) == 0)
			return QStringLiteral("Thunar");
		if (desktop.compare(QLatin1String("MATE"), Qt::CaseInsensitive) == 0)
			return QStringLiteral("Caja");
	}
#endif
	return QString();
}

bool shellExtensionRegistered()
{
	if (registeredForTest())
		return registeredForTest()();
	if (testRun() || !shellExtensionAvailable())
		return false;
#if defined(Q_OS_LINUX)
	return shellMenusWritten(desktopDataHome());
#elif defined(Q_OS_MACOS)
	return finderExtensionInUse();
#else
	return false;
#endif
}

bool registerShellExtension(bool unregister, QString *error)
{
	if (registerForTest())
		return registerForTest()(unregister);
	if (testRun() || !shellExtensionAvailable())
		return false;
#ifdef Q_OS_LINUX
	// for the current user, under the XDG data folder
	if (unregister)
		return removeShellMenus(desktopDataHome(), nullptr, error);
	return writeShellMenus(desktopDataHome(), desktopLauncher(), contextMenuFlags(), nullptr, error);
#elif defined(Q_OS_MACOS)
	// in the sandbox, only the user turns it on or off, in System Settings
	// (the Mac App Store edition's way: LibreMerge's own, upstream's
	// installer registering its extension)
	if (inAppSandbox())
	{
		showFinderExtensionSettings();
		return true;
	}
	// the extension of this LibreMerge made known to the system, then used
	// or ignored, as System Settings > Login Items & Extensions turns it
	// on or off
	QString output;
	if (!unregister && QFileInfo::exists(finderExtensionPath()))
		runPluginKit({ QStringLiteral("-a"), finderExtensionPath() }, &output);
	if (!runPluginKit({ QStringLiteral("-e"),
			unregister ? QStringLiteral("ignore") : QStringLiteral("use"),
			QStringLiteral("-i"), kFinderExtension }, &output)
		|| finderExtensionInUse() == unregister)
	{
		if (error != nullptr)
			*error = output.isEmpty()
				? QStringLiteral("pluginkit could not %1 %2").arg(
					unregister ? QStringLiteral("ignore") : QStringLiteral("use"), kFinderExtension)
				: output;
		return false;
	}
	return true;
#else
	if (error != nullptr)
		*error = QStringLiteral("no file manager menu yet");
	return false;
#endif
}

bool runShellMenuCommand(const QStringList &arguments, QStringList *compare)
{
	ShellCommand command;
	if (arguments.isEmpty() || !shellCommandFromName(arguments.first(), &command))
		return false;
	const QString first = shellSelection(0);
	const QString second = shellSelection(1);
	const QStringList compared = invokeShellCommand(command, arguments.mid(1));
	if (shellSelection(0) != first || shellSelection(1) != second)
		refreshShellMenus();
	// the modifier that turns the subfolders the other way is not read:
	// LibreMerge starts after the click, the key let go or out of reach
	// (Wayland)
	*compare = compared.isEmpty() ? QStringList() : shellCompareArguments(command, compared, false);
	return true;
}

void refreshShellMenus()
{
	if (registeredForTest() || testRun() || !shellExtensionAvailable())
		return;
#if defined(Q_OS_LINUX)
	const QString dataHome = desktopDataHome();
	if (shellMenusWritten(dataHome))
		writeShellMenus(dataHome, registeredLauncher(dataHome), contextMenuFlags());
#elif defined(Q_OS_MACOS)
	// the extension builds the menu at each click, from ContextMenuEnabled
	// and the items picked: only its texts are LibreMerge's to write
	writeFinderMenuTexts();
#endif
}

std::optional<QStringList> shellUrlArguments(const QUrl &url, bool *launched)
{
	if (url.scheme() != QLatin1String("libremerge") || url.host() != QLatin1String("compare")
		|| !url.userInfo().isEmpty() || url.port() != -1 || url.hasFragment()
		|| !(url.path().isEmpty() || url.path() == QLatin1String("/")))
		return std::nullopt;
	QStringList paths;
	bool compareAs = false;
	bool alter = false;
	bool launch = false;
	const QList<std::pair<QString, QString>> items = QUrlQuery(url).queryItems(QUrl::FullyDecoded);
	for (const auto &[key, value] : items)
	{
		if (key == QLatin1String("path"))
			paths.append(value);
		else if (key == QLatin1String("as") && value == QLatin1String("1") && !compareAs)
			compareAs = true;
		else if (key == QLatin1String("alter") && value == QLatin1String("1") && !alter)
			alter = true;
		else if (key == QLatin1String("launch") && value == QLatin1String("1") && !launch)
			launch = true;
		else
			return std::nullopt;
	}
	if (paths.isEmpty() || paths.size() > kMaxItems || (compareAs && paths.size() < 2))
		return std::nullopt;
	for (const QString &path : std::as_const(paths))
		if (!QDir::isAbsolutePath(path) || !QFileInfo::exists(path))
			return std::nullopt;
	// one item alone is Compare...'s, the selection window with it
	const ShellCommand command = compareAs ? ShellCommand::CompareAs
		: (paths.size() == 1 ? ShellCommand::CompareEllipsis : ShellCommand::Compare);
	if (launched != nullptr)
		*launched = launch;
	return shellCompareArguments(command, paths, alter);
}

void setShellRequestHandler(std::function<void(const QStringList &arguments)> handler)
{
	shellRequestHandler() = std::move(handler);
}

void startShellIntegration()
{
	if (testRun() || !shellExtensionAvailable())
		return;
#ifdef Q_OS_LINUX
	const QString dataHome = desktopDataHome();
	const bool registered = shellMenusWritten(dataHome);
	if (!QSettings().contains(kContextMenuEnabled)
		&& (registered || ((legacyServiceMenuWritten(dataHome) || installedHere())
			&& fileManagerWithoutMenu().isEmpty())))
	{
		QSettings().setValue(kContextMenuEnabled, unsigned(ContextMenuOn));
		writeShellMenus(dataHome, registeredLauncher(dataHome), ContextMenuOn);
	}
	else if (registered)
		// the launcher gone, the language changed
		writeShellMenus(dataHome, registeredLauncher(dataHome), contextMenuFlags());
	// the tasks in the entry that launches this LibreMerge: the AppImage's,
	// or the installed one's
	setUserTasksApplier([](const QList<UserTask> &tasks) {
		applyLauncherTasks(desktopDataHome(), desktopLauncher(), tasks, installedHere());
	});
#elif defined(Q_OS_MACOS)
	writeFinderMenuTexts();
	if (!QSettings().contains(kContextMenuEnabled) && installedHere())
	{
		QSettings().setValue(kContextMenuEnabled, unsigned(ContextMenuOn));
		// the sandbox's extension waits for the user to turn it on in
		// System Settings: nothing at startup turns it on for them
		if (!inAppSandbox())
			registerShellExtension(false);
	}
	setAppGroupValue(kContextMenuEnabled, contextMenuFlags());
	// the tasks in the Dock menu, done by this LibreMerge
	setUserTasksApplier([](const QList<UserTask> &tasks) {
		static QMenu *dock = nullptr;
		if (dock == nullptr)
		{
			dock = new QMenu();
			dock->setAsDockMenu();
		}
		dock->clear();
		for (const UserTask &task : tasks)
		{
			const QStringList arguments = task.arguments;
			QObject::connect(dock->addAction(task.text), &QAction::triggered, dock, [arguments]() {
				if (shellRequestHandler())
					shellRequestHandler()(arguments);
			});
		}
	});
#endif
}

void keepShellIntegrationForTest()
{
	testRun() = true;
}

void setShellExtensionForTest(std::function<bool()> registered,
	std::function<bool(bool unregister)> registerIt)
{
	registeredForTest() = std::move(registered);
	registerForTest() = std::move(registerIt);
}

void setShellExtensionAvailableForTest(std::optional<bool> available)
{
	availableForTest() = available;
}

void clearAllRecentItems()
{
	// MruHelper::ClearRecentCompares, then the combo boxes' histories
	// LibreMerge has: the paths (upstream's Files\Left, Right and Option)
	// and the file filter (Files\Ext)
	QSettings settings;
	settings.remove(QStringLiteral("RecentComparisons/List"));
	settings.remove(fileFilterHistoryKey());
	NewComparisonView::clearSavedHistory();
	// and those of Tools > Generate Patch
	for (const QString &key : patchHistoryKeys())
		settings.remove(key);
	// and the report's (Tools > Generate Report)
	settings.remove(reportHistoryGroup());
	// in the App Sandbox, the access kept to what was opened, too
	forgetRememberedPaths();
	// the fields that show them, at once
	for (QWidget *widget : QApplication::allWidgets())
	{
		if (auto *selector = qobject_cast<NewComparisonView *>(widget))
			selector->reloadHistory();
		else if (auto *filter = qobject_cast<FileFilterCombo *>(widget))
			if (filter->historyKey() == fileFilterHistoryKey())
				filter->loadHistory();
	}
}

} // namespace lm
