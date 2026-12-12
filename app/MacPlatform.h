// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QStringList>
#include <QVariant>

class QMenu;
class QWidget;

namespace lm
{

/** Hand macOS the application's Help menu (NSApplication's helpMenu),
    which it tops with its search field: the field finds the items of
    every menu by their titles and runs the one picked. Qt does not tell
    macOS which menu that is. */
void setHelpMenu(QMenu *menu);

/** The title of the menu macOS has for the Help menu, empty when it has
    none (for tests). */
QString helpMenuTitleForTest();

/** A native menu's items as "title<TAB>1|0", the flag telling whether
    the item carries a submenu; the application menu when menuTitle is
    empty, otherwise the top-level menu with that title (for tests: Qt
    merges menu actions into the application menu by role). */
QStringList appMenuItemsForTest(const QString &menuTitle = QString());

/** Bring the application to the front, so macOS installs the active
    window's menu bar (for tests launched from a terminal). */
void activateAppForTest();

/** Leave unanswered what asks the application to quit from outside: the
    Dock's Quit, a script, a tool that closes applications without a window
    (for tests: a selftest shows none, and AppKit ends a process asked to
    quit there and then, its checks unfinished, with the exit code of a
    success). */
void ignoreQuitRequestsForTest();

/** Whether the system is set to its dark appearance, whatever the
    application asks for its own windows. */
bool systemAppearanceIsDark();

/** A security-scoped bookmark of a path LibreMerge may open now, for it to
    open the path again in a later run in the App Sandbox; empty when the
    sandbox gave it no access to the path. */
QByteArray securityScopedBookmark(const QString &path);

/** Start the access a security-scoped bookmark keeps, for the rest of the
    run: the path it leads to, empty when it leads nowhere now; stale when
    it should be made again. */
QString startSecurityScopedAccess(const QByteArray &bookmark, bool *stale);

/** Stop the access started for path. */
void stopSecurityScopedAccess(const QString &path);

/** An open panel at folder, for the user to let LibreMerge open it or a
    folder above it, with the message on top and the prompt as its button:
    the folder picked, empty for Cancel. */
QString askFolderAccess(QWidget *parent, const QString &folder, const QString &message,
	const QString &prompt);

/** The app group LibreMerge shares with its Finder extension in the Mac
    App Store edition (LMAppGroup in Info.plist), empty in the others. */
QString appGroup();

/** A value for the Finder extension to read, in the app group's
    preferences: a number or a text; nothing without an app group. */
void setAppGroupValue(const QString &key, const QVariant &value);

/** The user's choice of the Finder extension, in System Settings: whether
    it is on (FIFinderSyncController). */
bool finderExtensionEnabled();

/** System Settings at the Finder's extensions, for the user to turn
    LibreMerge's on or off: the sandbox lets nothing else do it. */
void showFinderExtensionSettings();

/** Open files in an application, as LaunchServices does (the files the
    sandbox lets LibreMerge open, given to it): the one at appPath, or the
    default text editor when appPath is empty; whether it was asked to. */
bool openWithApplication(const QStringList &files, const QString &appPath);

/** The application of that name or path (open -a), empty when there is
    none. */
QString applicationPath(const QString &nameOrPath);

} // namespace lm
