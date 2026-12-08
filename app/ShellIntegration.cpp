// SPDX-License-Identifier: GPL-3.0-or-later
#include "ShellIntegration.h"

#include "EngineOptions.h"
#include "FileFilterCombo.h"
#include "FileFilters.h"
#include "NewComparisonView.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QCursor>
#include <QFile>
#include <QGuiApplication>
#include <QMenu>
#include <QSettings>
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
	static const bool sandboxed = QFile::exists(QStringLiteral("/.flatpak-info"));
	return !sandboxed;
}

bool shellExtensionRegistered()
{
	if (registeredForTest())
		return registeredForTest()();
	return false;
}

bool registerShellExtension(bool unregister, QString *error)
{
	if (registerForTest())
		return registerForTest()(unregister);
	if (error != nullptr)
		*error = QStringLiteral("no file manager menu yet");
	return false;
}

void setShellExtensionForTest(std::function<bool()> registered,
	std::function<bool(bool unregister)> registerIt)
{
	registeredForTest() = std::move(registered);
	registerForTest() = std::move(registerIt);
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
