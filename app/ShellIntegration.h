// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <optional>
#include <QList>
#include <QString>
#include <QStringList>

#include "CommandLine.h"

class QUrl;

/**
 * WinMerge's shell integration (PropShell, ShellExtension's
 * WinMergeContextMenu, CMergeApp::CreateUserTasks): the file manager's
 * context menu, simple or advanced, that remembers the left and middle
 * items picked; the tasks of the application's icon menu (the jump list
 * upstream: the Dock menu on macOS, the launcher's actions on Linux); and
 * the recent items cleared at once. The values keep WinMerge's names
 * (ContextMenuEnabled, UserTasksFlags, FirstSelection, SecondSelection),
 * outside the options, as upstream keeps them outside its options manager.
 */
namespace lm
{

/** ContextMenuEnabled's bits (CONTEXT_F_*). */
enum ContextMenuFlag : unsigned
{
	ContextMenuOn = 0x01,        ///< the menu is shown
	ContextMenuAdvanced = 0x02,  ///< Select Left, Compare... and the rest
	ContextMenuCompareAs = 0x04, ///< the advanced menu's Compare As
};
/** ContextMenuEnabled, none of the bits until it is saved. */
unsigned contextMenuFlags();
void setContextMenuFlags(unsigned flags);

/** UserTasksFlags' bits (MergeCmdLineInfo::UserTaskFlags). */
enum UserTaskFlag : unsigned
{
	NewTextCompareTask = 0x0001,
	NewTableCompareTask = 0x0002,
	NewBinaryCompareTask = 0x0004,
	NewImageCompareTask = 0x0008,
	NewWebpageCompareTask = 0x0010,
	NewFolderCompareTask = 0x0020,
	ClipboardCompareTask = 0x1000,
	ShowOptionsDialogTask = 0x8000,
};
/** A task of the application's icon menu: its text and the command line
    that does it. */
struct UserTask
{
	unsigned flag;
	QString text;
	QStringList arguments;
};
/** The tasks LibreMerge can do, in upstream's order: a new text
    comparison and the options. Upstream's new table, binary, image, web
    page and folder comparisons and its clipboard comparison are left out:
    LibreMerge opens none of them empty. */
QList<UserTask> availableUserTasks();
/** CreateUserTasks: those of them the flags ask for. */
QList<UserTask> userTasks(unsigned flags);
/** UserTasksFlags, none of the bits until it is saved. */
unsigned userTasksFlags();
/** Save them and put the tasks in place (JumpList::AddUserTasks). */
void setUserTasksFlags(unsigned flags);
/** What puts the tasks in place: the Dock menu, the launcher's actions. */
void setUserTasksApplier(std::function<void(const QList<UserTask> &)> apply);

/** The advanced menu's state (WinMergeContextMenu's MENU_*). */
enum class ShellMenuState
{
	Hidden,
	Simple,
	OneSelectionNoPrevious,  ///< one item, none picked before
	OneSelectionPrevious,    ///< one item, the left one picked before
	OneSelectionTwoPrevious, ///< one item, the left and middle ones picked
	TwoSelections,
	ThreeSelections,
};
/** A command of the menu (WinMergeContextMenu's CMD_*). */
enum class ShellCommand
{
	Compare,
	CompareEllipsis,
	CompareAs,
	SelectLeft,
	SelectMiddle,
	ReselectLeft,
};
struct ShellMenuItem
{
	ShellCommand command;
	QString text; ///< with its accelerator
	bool enabled; ///< false past three items
};
/** FirstSelection (0) and SecondSelection (1), empty when not picked. */
QString shellSelection(int index);
/** UpdateMenuState: the menu for that many items selected. */
ShellMenuState shellMenuState(unsigned flags, int itemCount,
	const QString &first, const QString &second);
/** GetMenuItemList: its items; Compare As only for a file, the first
    item selected deciding as upstream. */
QList<ShellMenuItem> shellMenuItems(ShellMenuState state, unsigned flags,
	int itemCount, bool firstIsFolder);
/** InvokeCommand on the items selected: a selection remembers or
    forgets the items picked and returns nothing; a comparison returns
    the items to compare, the ones picked before first, and forgets them. */
QStringList invokeShellCommand(ShellCommand command, const QStringList &items);
/** FormatCmdLine: LibreMerge's arguments for comparing those items, the
    subfolders as Options > Compare > Folder includes them unless the
    modifier was held. Where upstream would leave both out when the
    modifier turns them off, -r- says so. */
QStringList shellCompareArguments(ShellCommand command, const QStringList &items,
	bool alterSubfolders);

/** CMergeApp::ShowCompareAsMenu: the window the paths compare in, picked
    from the selection screen's Compare As menu (upstream's Archive
    taken, which upstream drops), opened at the mouse; none when the menu
    closes with nothing picked. */
std::optional<CommandLine::WindowType> chooseCompareAsWindow();
/** Whether that menu opens at the mouse: not on Wayland, where a program
    knows nothing of the mouse outside its windows and opens no menu
    without one of them. The selection screen opens there instead, with
    the paths and its Compare As menu. */
bool compareAsMenuAtMouse();

/** The file manager's menu item (--shell-menu <command> <items>),
    InvokeCommand: a selection remembered and the menus written again for
    it, none to compare; or the arguments of the comparison, the items
    picked before first, in *compare. False for no such command. */
bool runShellMenuCommand(const QStringList &arguments, QStringList *compare);
/** The menus written again for the menu's state where they are in place
    (Linux: Dolphin, Nemo and Nautilus read the files LibreMerge writes;
    macOS: the Finder extension reads the texts of its items in
    LibreMerge's preferences, as ShellMenu.<command>). */
void refreshShellMenus();
/** The Finder menu's comparison (macOS), which the extension asks of
    LibreMerge with a URL: libremerge://compare?path=...&path=...[&as=1]
    [&alter=1][&launch=1], one to three paths that are there, Compare As
    for two or three, the subfolders turned the other way with alter,
    LibreMerge launched for it with launch (*launched). Its arguments, as
    shellCompareArguments makes them, and nothing for any other URL: any
    program, a web page too, may open one. */
std::optional<QStringList> shellUrlArguments(const QUrl &url, bool *launched = nullptr);
/** What handles a request of the shell's while LibreMerge runs, with the
    arguments of its command line: the Dock menu's tasks go there (macOS). */
void setShellRequestHandler(std::function<void(const QStringList &arguments)> handler);
/** As LibreMerge starts: the menu registered as WinMerge's installer
    leaves it, the simple menu on, when ContextMenuEnabled was never set
    and the AppImage's desktop integration, the menu of before 1.8 or an
    installed LibreMerge says so (macOS: one in an Applications folder);
    the menus written again; the tasks of the application's icon menu put
    in place. */
void startShellIntegration();
/** For tests: neither the menus nor the icon menu's tasks of the user
    are read or written, but through setShellExtensionForTest. */
void keepShellIntegrationForTest();

/** Whether this LibreMerge can put its menu in the file manager: not
    from a Flatpak sandbox, which cannot reach the file manager's files. */
bool shellExtensionAvailable();
/** The file manager of the user's desktop when LibreMerge has no menu
    for it, Thunar on Xfce and Caja on MATE: there the menu is neither
    offered nor put in place. Empty elsewhere, and always on macOS. */
QString fileManagerWithoutMenu();
/** IsShellExtensionRegistered: the menu is in place for this user. */
bool shellExtensionRegistered();
/** RegisterShellExtension for the current user: put the menu in place,
    or take it away. */
bool registerShellExtension(bool unregister, QString *error = nullptr);
/** For tests: what is registered, and what Register and Unregister do,
    instead of the file manager's; an empty function brings it back. */
void setShellExtensionForTest(std::function<bool()> registered,
	std::function<bool(bool unregister)> registerIt);
/** For tests: the menu offered as outside a Flatpak sandbox (true) or
    not, as inside one (false), wherever the tests run; std::nullopt
    brings back the sandbox's answer. */
void setShellExtensionAvailableForTest(std::optional<bool> available);

/** OnClearAllRecentItems: the recent comparisons and the histories of the
    paths and of the file filter. */
void clearAllRecentItems();

} // namespace lm
