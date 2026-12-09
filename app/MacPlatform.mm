// SPDX-License-Identifier: GPL-3.0-or-later
// What LibreMerge asks of AppKit directly, where Qt has nothing for it.
#include "MacPlatform.h"

#include <QMenu>
#include <QString>
#include <QStringList>

#import <AppKit/AppKit.h>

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
		// the top-level menu titles themselves
		for (NSMenuItem *item in mainMenu.itemArray)
			items.append(QString::fromNSString(item.title) + QLatin1Char('\t')
				+ (item.hasSubmenu ? QLatin1Char('1') : QLatin1Char('0')));
		return items;
	}
	NSMenu *appMenu = [mainMenu itemAtIndex:0].submenu;
	if (!menuTitle.isEmpty())
	{
		NSMenuItem *top = [mainMenu itemWithTitle:menuTitle.toNSString()];
		appMenu = top != nil ? top.submenu : nil;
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

} // namespace lm
