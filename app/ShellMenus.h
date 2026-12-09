// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include "ShellIntegration.h"

/**
 * The file managers' context menu on Linux, for the current user: what
 * WinMerge's shell extension shows in the Explorer, for Dolphin (service
 * menus), Nemo (actions) and Nautilus (a nautilus-python extension), all
 * under the XDG data folder. Dolphin and Nemo read their files at each
 * click, so the files are written again for each state of the menu (the
 * items picked as the left and middle ones, ContextMenuEnabled); the
 * Nautilus extension reads the menus LibreMerge wrote for it, at each
 * click too. An item runs LibreMerge with --shell-menu, the command and
 * the items selected.
 */
namespace lm
{

/** The command of --shell-menu for a menu's command, and back. */
QString shellCommandName(ShellCommand command);
bool shellCommandFromName(const QString &name, ShellCommand *command);
/** A menu item's text without its accelerator, "&&" left as one "&". */
QString plainLabel(QString text);

/** Whether LibreMerge's menus are in the data folder. */
bool shellMenusWritten(const QString &dataHome);
/** The program they run, as registered; empty without them. */
QString shellMenusLauncher(const QString &dataHome);
/** Write them for the menu's state, the files of the last state gone:
    the items for one, two, three and more items selected, the left and
    middle ones picked as FirstSelection and SecondSelection say. The
    menu written before 1.8 (Dolphin's "Compare with LibreMerge") goes. */
bool writeShellMenus(const QString &dataHome, const QString &launcher, unsigned flags,
	QStringList *written = nullptr, QString *error = nullptr);
/** Take them away, the one written before 1.8 too. */
bool removeShellMenus(const QString &dataHome, QStringList *removed = nullptr,
	QString *error = nullptr);
/** Dolphin's "Compare with LibreMerge" that LibreMerge wrote before 1.8,
    in place of the menus of the Options. */
bool legacyServiceMenuWritten(const QString &dataHome);

/** The tasks of the application's icon menu (upstream's jump list) as the
    actions of its desktop entry: the entry LibreMerge wrote for the
    AppImage gets them when it launches that launcher, or else, for an
    installed LibreMerge (mayCopy), a copy of the installed entry in the
    user's folder, which shadows it and goes when no task is left. */
bool applyLauncherTasks(const QString &dataHome, const QString &launcher,
	const QList<UserTask> &tasks, bool mayCopy = true, QString *error = nullptr);

} // namespace lm
