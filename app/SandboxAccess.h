// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

class QWidget;

namespace lm
{

/** Whether LibreMerge runs in macOS's App Sandbox, as the Mac App Store
    edition does: it reaches then only the files and folders the user
    picked in a dialog, dropped on it or opened it with, and those it was
    given in an earlier run (security-scoped bookmarks). */
bool inAppSandbox();

/** Start the access LibreMerge was given in an earlier run to path or to a
    folder above it, without asking: whether it may read path now. Always
    true outside the sandbox. */
bool resumeAccess(const QString &path);

/** Paths about to be opened, wherever they came from (the command line,
    the Finder's menu, a recent comparison, a project): each LibreMerge may
    read kept for later runs, each it may not asked for, its folder (the
    folder itself for a folder) through an open panel that says why. False
    once the user declined one; always true outside the sandbox. */
bool ensureAccess(QWidget *parent, const QStringList &paths);

/** A path the user just picked in one of Qt's dialogs to save to: in the
    sandbox, the access Qt keeps for it held for the rest of the run, for
    what writes it without Qt's files (a comparison's save, an image's). */
void holdAccess(const QString &path);

/** Ask the user for a folder that something is to be written in (a
    backup beside its file), with the reason: whether LibreMerge may write
    there now. Always false outside the sandbox. */
bool requestFolderAccess(QWidget *parent, const QString &folder, const QString &reason);

/** The folders the user let LibreMerge open (Options > System), as they
    were given. */
QStringList allowedFolders();

/** Start the access to every allowed folder, at startup: what LibreMerge
    keeps in them (its temporary and backup folders, filters, the files a
    comparison reads from there) open without a question. */
void startAllowedFolders();

/** Ask the user for a folder to add to the allowed ones (Options >
    System's Add): whether one was added. */
bool askToAllowFolder(QWidget *parent);

/** Keep the access to a folder the user just picked or let LibreMerge
    open, in the list of allowed folders; whether it could be kept. */
bool allowFolder(const QString &folder);

/** Take a folder off the list, with the files and folders kept under it. */
void forgetFolder(const QString &folder);

/** Forget the files and folders kept as they were opened, the allowed
    folders staying (Clear all recent items). */
void forgetRememberedPaths();

/** For tests: what the sandbox's access takes, in place of macOS's (the
    bookmark of a path, empty when it cannot be made; the path a bookmark
    leads to, started, empty when it cannot be; whether a path can be read;
    the folder the user picks in the open panel, empty for Cancel); and
    LibreMerge behaving as in the sandbox with it. std::nullopt brings
    back macOS's, and whether the process is in the sandbox. */
struct SandboxBackend
{
	std::function<QByteArray(const QString &)> bookmark;
	std::function<QString(const QByteArray &, bool *stale)> start;
	std::function<void(const QString &)> stop;
	std::function<bool(const QString &)> readable;
	std::function<QString(QWidget *, const QString &folder, const QString &message)> askFolder;
};
void setSandboxForTest(std::optional<SandboxBackend> backend);

/** For tests: the paths kept as they were opened, most recent first. */
QStringList rememberedPathsForTest();

} // namespace lm
