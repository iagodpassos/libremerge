// SPDX-License-Identifier: GPL-3.0-or-later
// What LibreMerge asks of AppKit directly, where Qt has nothing for it.
#include "MacPlatform.h"

#include <QMenu>
#include <QString>
#include <QStringList>
#include <QWidget>

#import <AppKit/AppKit.h>
#import <FinderSync/FinderSync.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <pwd.h>
#include <unistd.h>

/** Takes the quit Apple event in AppKit's place, and does nothing. */
@interface LmQuitRequests : NSObject
- (void)ignore:(NSAppleEventDescriptor *)event withReply:(NSAppleEventDescriptor *)reply;
@end

@implementation LmQuitRequests
- (void)ignore:(NSAppleEventDescriptor *)event withReply:(NSAppleEventDescriptor *)reply
{
	Q_UNUSED(event);
	Q_UNUSED(reply);
}
@end

namespace lm
{

void setHelpMenu(QMenu *menu)
{
	NSMenu *native = menu != nullptr ? menu->toNSMenu() : nil;
	if (native != nil)
		[NSApp setHelpMenu:native];
}

QString helpMenuTitleForTest()
{
	NSMenu *help = [NSApp helpMenu];
	return help != nil ? QString::fromNSString([help title]) : QString();
}

void activateAppForTest()
{
	[NSApp activateIgnoringOtherApps:YES];
}

void ignoreQuitRequestsForTest()
{
	static LmQuitRequests *requests = [[LmQuitRequests alloc] init];
	const auto install = []() {
		[[NSAppleEventManager sharedAppleEventManager] setEventHandler:requests
			andSelector:@selector(ignore:withReply:)
			forEventClass:kCoreEventClass andEventID:kAEQuitApplication];
	};
	install();
	// AppKit puts its own handler in when the application finishes
	// launching, which a selftest reaches with its first events
	[[NSNotificationCenter defaultCenter]
		addObserverForName:NSApplicationDidFinishLaunchingNotification object:nil queue:nil
		usingBlock:^(NSNotification *) { install(); }];
}

QStringList appMenuItemsForTest(const QString &menuTitle)
{
	QStringList items;
	NSMenu *mainMenu = [NSApp mainMenu];
	if (mainMenu == nil || mainMenu.numberOfItems == 0)
		return items;
	if (menuTitle == QStringLiteral("*"))
	{
		// The displayed title belongs to NSMenu. Its parent item can have
		// a different title, e.g. AppKit's system language name for Edit.
		for (NSMenuItem *item in mainMenu.itemArray)
			if (!item.isHidden && item.hasSubmenu)
				items.append(QString::fromNSString(item.submenu.title) + QStringLiteral("\t1"));
		return items;
	}
	NSMenu *appMenu = [mainMenu itemAtIndex:0].submenu;
	if (!menuTitle.isEmpty())
	{
		appMenu = nil;
		for (NSMenuItem *item in mainMenu.itemArray)
			if (!item.isHidden && [item.submenu.title isEqualToString:menuTitle.toNSString()])
			{
				appMenu = item.submenu;
				break;
			}
	}
	for (NSMenuItem *item in appMenu.itemArray)
	{
		if (item.isSeparatorItem || item.isHidden)
			continue;
		items.append(QString::fromNSString(item.title)
			+ QLatin1Char('\t')
			+ (item.hasSubmenu ? QLatin1Char('1') : QLatin1Char('0')));
	}
	return items;
}

/** The system's own appearance setting (AppleInterfaceStyle), whatever
    the application asks for its windows. */
bool systemAppearanceIsDark()
{
	NSString *style = [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleInterfaceStyle"];
	return style != nil && [style caseInsensitiveCompare:@"Dark"] == NSOrderedSame;
}

namespace
{
/** The URLs whose security-scoped access was started, by their path. */
NSMutableDictionary<NSString *, NSURL *> *startedURLs()
{
	static NSMutableDictionary<NSString *, NSURL *> *urls = [[NSMutableDictionary alloc] init];
	return urls;
}
} // namespace

QByteArray securityScopedBookmark(const QString &path)
{
	@autoreleasepool {
		NSURL *url = [NSURL fileURLWithPath:path.toNSString()];
		NSError *error = nil;
		NSData *data = [url bookmarkDataWithOptions:NSURLBookmarkCreationWithSecurityScope
			includingResourceValuesForKeys:nil relativeToURL:nil error:&error];
		return data != nil ? QByteArray::fromNSData(data) : QByteArray();
	}
}

QString startSecurityScopedAccess(const QByteArray &bookmark, bool *stale)
{
	@autoreleasepool {
		BOOL isStale = NO;
		NSError *error = nil;
		// no volume mounted, no question asked, for a bookmark of a disk or
		// a server not there now
		NSURL *url = [NSURL URLByResolvingBookmarkData:bookmark.toNSData()
			options:NSURLBookmarkResolutionWithSecurityScope | NSURLBookmarkResolutionWithoutUI
				| NSURLBookmarkResolutionWithoutMounting
			relativeToURL:nil bookmarkDataIsStale:&isStale error:&error];
		if (url == nil || ![url startAccessingSecurityScopedResource])
			return QString();
		if (stale != nullptr)
			*stale = isStale;
		NSString *path = url.path;
		NSURL *before = startedURLs()[path];
		if (before != nil)
			[before stopAccessingSecurityScopedResource];
		startedURLs()[path] = url;
		return QString::fromNSString(path);
	}
}

void stopSecurityScopedAccess(const QString &path)
{
	@autoreleasepool {
		NSString *key = path.toNSString();
		NSURL *url = startedURLs()[key];
		if (url == nil)
			return;
		[url stopAccessingSecurityScopedResource];
		[startedURLs() removeObjectForKey:key];
	}
}

QString askFolderAccess(QWidget *parent, const QString &folder, const QString &message,
	const QString &prompt)
{
	Q_UNUSED(parent);
	@autoreleasepool {
		NSOpenPanel *panel = [NSOpenPanel openPanel];
		panel.canChooseDirectories = YES;
		panel.canChooseFiles = NO;
		panel.allowsMultipleSelection = NO;
		panel.canCreateDirectories = NO;
		panel.showsHiddenFiles = NO;
		// at the folder itself: Allow with nothing picked gives it
		panel.directoryURL = [NSURL fileURLWithPath:folder.toNSString() isDirectory:YES];
		panel.message = message.toNSString();
		panel.prompt = prompt.toNSString();
		if ([panel runModal] != NSModalResponseOK || panel.URL == nil)
			return QString();
		return QString::fromNSString(panel.URL.path);
	}
}

QString appGroup()
{
	@autoreleasepool {
		id group = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"LMAppGroup"];
		return [group isKindOfClass:[NSString class]] ? QString::fromNSString(group) : QString();
	}
}

void setAppGroupValue(const QString &key, const QVariant &value)
{
	const QString group = appGroup();
	if (group.isEmpty())
		return;
	@autoreleasepool {
		NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:group.toNSString()];
		NSString *name = key.toNSString();
		if (value.typeId() == QMetaType::QString)
			[defaults setObject:value.toString().toNSString() forKey:name];
		else
			[defaults setInteger:value.toLongLong() forKey:name];
	}
}

bool finderExtensionEnabled()
{
	return FIFinderSyncController.extensionEnabled;
}

void showFinderExtensionSettings()
{
	[FIFinderSyncController showExtensionManagementInterface];
}

bool openWithApplication(const QStringList &files, const QString &appPath)
{
	@autoreleasepool {
		NSMutableArray<NSURL *> *urls = [NSMutableArray array];
		for (const QString &file : files)
			[urls addObject:[NSURL fileURLWithPath:file.toNSString()]];
		NSURL *app = nil;
		if (appPath.isEmpty())
			app = [[NSWorkspace sharedWorkspace] URLForApplicationToOpenContentType:UTTypePlainText];
		else
			app = [NSURL fileURLWithPath:appPath.toNSString() isDirectory:YES];
		if (app == nil || urls.count == 0)
			return false;
		NSWorkspaceOpenConfiguration *configuration = [NSWorkspaceOpenConfiguration configuration];
		configuration.activates = YES;
		[[NSWorkspace sharedWorkspace] openURLs:urls withApplicationAtURL:app
			configuration:configuration completionHandler:nil];
		return true;
	}
}

QString applicationPath(const QString &nameOrPath)
{
	@autoreleasepool {
		if (nameOrPath.startsWith(QLatin1Char('/')))
			return [[NSFileManager defaultManager] fileExistsAtPath:nameOrPath.toNSString()]
				? nameOrPath : QString();
		NSString *name = nameOrPath.toNSString();
		if (![name.pathExtension isEqualToString:@"app"])
			name = [name stringByAppendingPathExtension:@"app"];
		for (NSString *folder in @[ @"/Applications", @"/System/Applications",
				@"/System/Applications/Utilities", @"/Applications/Utilities",
				// the user's own, not the sandbox's container
				[@(getpwuid(getuid())->pw_dir) stringByAppendingPathComponent:@"Applications"] ])
		{
			NSString *path = [folder stringByAppendingPathComponent:name];
			if ([[NSFileManager defaultManager] fileExistsAtPath:path])
				return QString::fromNSString(path);
		}
		return QString();
	}
}

} // namespace lm
