// SPDX-License-Identifier: GPL-3.0-or-later
// LibreMerge's menu in the Finder: WinMerge's shell extension
// (WinMergeContextMenu) as a Finder Sync extension. The menu is the simple
// one or the advanced one by ContextMenuEnabled, read from LibreMerge's
// preferences through the sandbox's exception for them (from the app group
// LibreMerge writes them to in the Mac App Store edition, which takes no
// such exception), in the texts LibreMerge wrote there in its language; the left and middle items picked
// (upstream's FirstSelection and SecondSelection) are the extension's own
// preferences, which the sandbox lets it write. A comparison opens in the
// LibreMerge this extension came with, through its libremerge:// URL: the
// arguments of a program launched from an extension do not reach it.
#import <Cocoa/Cocoa.h>
#import <FinderSync/FinderSync.h>

// LibreMerge's preferences (QSettings' domain for it)
static CFStringRef const kHostDomain = CFSTR("com.libremerge.LibreMerge");
// ContextMenuEnabled's bits (CONTEXT_F_*)
static const NSInteger kMenuOn = 0x01;
static const NSInteger kMenuAdvanced = 0x02;
static const NSInteger kMenuCompareAs = 0x04;
// WinMergeContextMenu's MaxFileCount
static const NSUInteger kMaxItems = 3;
static NSString *const kSelections[2] = { @"FirstSelection", @"SecondSelection" };

// WinMergeContextMenu's MENU_*
typedef NS_ENUM(NSInteger, LMMenuState) {
	LMMenuHidden,
	LMMenuSimple,
	LMMenuOneNoPrevious,
	LMMenuOnePrevious,
	LMMenuOneTwoPrevious,
	LMMenuTwo,
	LMMenuThree,
};

@interface LMFinderSync : FIFinderSync
@end

@implementation LMFinderSync

- (instancetype)init
{
	self = [super init];
	if (self != nil)
		// the menu on the items of any folder, as upstream's on any file
		[FIFinderSyncController defaultController].directoryURLs =
			[NSSet setWithObject:[NSURL fileURLWithPath:@"/"]];
	return self;
}

/** The preferences of the app group shared with LibreMerge (LMAppGroup in
    Info.plist, the Mac App Store edition's), nil without one. */
static NSUserDefaults *groupDefaults(void)
{
	static NSUserDefaults *defaults = nil;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		id group = [[NSBundle mainBundle] objectForInfoDictionaryKey:@"LMAppGroup"];
		if ([group isKindOfClass:[NSString class]] && [group length] > 0)
			defaults = [[NSUserDefaults alloc] initWithSuiteName:group];
	});
	return defaults;
}

/** A value of LibreMerge's preferences, as they are now. */
static id hostValue(NSString *key)
{
	if (groupDefaults() != nil)
		return [groupDefaults() objectForKey:key];
	return CFBridgingRelease(CFPreferencesCopyAppValue((__bridge CFStringRef)key, kHostDomain));
}

static NSInteger contextMenuFlags(void)
{
	if (groupDefaults() == nil)
		CFPreferencesAppSynchronize(kHostDomain);
	id flags = hostValue(@"ContextMenuEnabled");
	return [flags isKindOfClass:[NSNumber class]] ? [flags integerValue] : 0;
}

/** The item's text as LibreMerge wrote it, in its language; the English
    one before LibreMerge wrote any. */
static NSString *menuText(NSString *command, NSString *english)
{
	id text = hostValue([@"ShellMenu." stringByAppendingString:command]);
	return [text isKindOfClass:[NSString class]] && [text length] > 0 ? text : english;
}

static NSString *selection(NSUInteger index)
{
	NSString *path = [[NSUserDefaults standardUserDefaults] stringForKey:kSelections[index]];
	return path != nil ? path : @"";
}

static void setSelection(NSUInteger index, NSString *path)
{
	[[NSUserDefaults standardUserDefaults] setObject:path forKey:kSelections[index]];
}

/** The items selected in the Finder. */
static NSArray<NSURL *> *selectedItems(void)
{
	NSArray<NSURL *> *items = [FIFinderSyncController defaultController].selectedItemURLs;
	return items != nil ? items : @[];
}

static NSArray<NSString *> *pathsOf(NSArray<NSURL *> *items)
{
	NSMutableArray<NSString *> *paths = [NSMutableArray arrayWithCapacity:items.count];
	for (NSURL *item in items)
		[paths addObject:item.path];
	return paths;
}

/** UpdateMenuState. */
static LMMenuState menuState(NSInteger flags, NSUInteger count)
{
	if ((flags & kMenuOn) == 0 || count == 0)
		return LMMenuHidden;
	if ((flags & kMenuAdvanced) == 0)
		return LMMenuSimple;
	NSString *first = selection(0);
	NSString *second = selection(1);
	if (count == 1 && first.length == 0)
		return LMMenuOneNoPrevious;
	if (count == 1 && second.length == 0)
		return LMMenuOnePrevious;
	if (count == 1)
		return LMMenuOneTwoPrevious;
	if (count == 2)
		return LMMenuTwo;
	return LMMenuThree;
}

static BOOL isFolder(NSURL *item)
{
	NSNumber *folder = nil;
	if (item.hasDirectoryPath)
		return YES;
	[item getResourceValue:&folder forKey:NSURLIsDirectoryKey error:nil];
	return folder.boolValue;
}

/** GetMenuItemList: the items, each with LibreMerge's icon, disabled past
    three items selected. */
- (NSMenu *)menuForMenuKind:(FIMenuKind)kind
{
	NSMenu *menu = [[NSMenu alloc] initWithTitle:@""];
	menu.autoenablesItems = NO;
	if (kind != FIMenuKindContextualMenuForItems)
		return menu;
	NSArray<NSURL *> *items = selectedItems();
	const NSInteger flags = contextMenuFlags();
	const LMMenuState state = menuState(flags, items.count);
	const BOOL enabled = items.count <= kMaxItems;
	const BOOL compareAs = (flags & kMenuCompareAs) != 0 && items.count > 0 && !isFolder(items.firstObject);
	NSImage *icon = [[[NSBundle bundleForClass:[self class]] imageForResource:@"AppIcon"] copy];
	icon.size = NSMakeSize(16, 16);
	void (^add)(NSString *, SEL) = ^(NSString *title, SEL action) {
		NSMenuItem *item = [menu addItemWithTitle:title action:action keyEquivalent:@""];
		item.image = icon;
		item.enabled = enabled;
	};
	void (^addCompare)(void) = ^{
		add(menuText(@"compare", @"Compare"), @selector(compare:));
		if (compareAs)
			add(menuText(@"compare-as", @"Compare As"), @selector(compareAs:));
	};
	switch (state)
	{
	case LMMenuHidden:
		break;
	case LMMenuSimple:
		// upstream's IDS_CONTEXT_MENU, the application's name
		add(@"LibreMerge", @selector(compare:));
		break;
	case LMMenuOneNoPrevious:
		add(menuText(@"select-left", @"Select Left"), @selector(selectLeft:));
		add(menuText(@"compare-ellipsis", @"Compare..."), @selector(compareEllipsis:));
		break;
	case LMMenuOnePrevious:
		addCompare();
		add(menuText(@"select-middle", @"Select Middle"), @selector(selectMiddle:));
		add(menuText(@"reselect-left", @"Re-select Left"), @selector(reselectLeft:));
		break;
	case LMMenuOneTwoPrevious:
		addCompare();
		add(menuText(@"reselect-left", @"Re-select Left"), @selector(reselectLeft:));
		break;
	case LMMenuTwo:
	case LMMenuThree:
		addCompare();
		break;
	}
	return menu;
}

/** A path for the URL's query: what is not a letter, a digit or one of
    "-._~/" percent-encoded, so that "&", "=" and "+" stay in the path. */
static NSString *queryValue(NSString *path)
{
	static NSCharacterSet *plain;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		plain = [NSCharacterSet characterSetWithCharactersInString:
			@"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~/"];
	});
	return [path stringByAddingPercentEncodingWithAllowedCharacters:plain];
}

/** Compare the paths in LibreMerge (upstream runs WinMerge with them): the
    subfolders turned the other way with the Option key held, upstream's
    Ctrl; launch=1 when LibreMerge is not running, for it to quit again when
    the comparison is called off (upstream's ends with nothing to do). */
static void compare(NSArray<NSString *> *paths, BOOL compareAs)
{
	// the LibreMerge this extension is in: Contents/PlugIns/<extension>
	NSURL *app = [NSBundle mainBundle].bundleURL;
	for (int i = 0; i < 3; ++i)
		app = app.URLByDeletingLastPathComponent;
	NSString *appPath = app.URLByResolvingSymlinksInPath.path;
	BOOL running = NO;
	for (NSRunningApplication *other in [NSWorkspace sharedWorkspace].runningApplications)
		running = running || [other.bundleURL.URLByResolvingSymlinksInPath.path isEqualToString:appPath];
	NSMutableArray<NSString *> *query = [NSMutableArray array];
	for (NSString *path in paths)
		[query addObject:[@"path=" stringByAppendingString:queryValue(path)]];
	if (compareAs)
		[query addObject:@"as=1"];
	if (([NSEvent modifierFlags] & NSEventModifierFlagOption) != 0)
		[query addObject:@"alter=1"];
	if (!running)
		[query addObject:@"launch=1"];
	NSURL *url = [NSURL URLWithString:[@"libremerge://compare?"
		stringByAppendingString:[query componentsJoinedByString:@"&"]]];
	if (url == nil)
		return;
	[[NSWorkspace sharedWorkspace] openURLs:@[ url ] withApplicationAtURL:app
		configuration:[NSWorkspaceOpenConfiguration configuration]
		completionHandler:^(NSRunningApplication *running, NSError *error) {
			(void)running;
			if (error != nil)
				// whichever LibreMerge the system has for the URL
				[[NSWorkspace sharedWorkspace] openURL:url];
		}];
}

/** InvokeCommand's comparison: the items picked before first, forgotten. */
- (void)compareItems:(BOOL)compareAs
{
	NSArray<NSURL *> *items = selectedItems();
	if (items.count == 0 || items.count > kMaxItems)
		return;
	NSArray<NSString *> *paths = pathsOf(items);
	const LMMenuState state = menuState(contextMenuFlags(), items.count);
	if (state == LMMenuOnePrevious)
	{
		paths = @[ selection(0), paths.firstObject ];
		setSelection(0, @"");
		setSelection(1, @"");
	}
	else if (state == LMMenuOneTwoPrevious)
	{
		paths = @[ selection(0), selection(1), paths.firstObject ];
		setSelection(0, @"");
		setSelection(1, @"");
	}
	compare(paths, compareAs);
}

- (IBAction)compare:(id)sender
{
	(void)sender;
	[self compareItems:NO];
}

- (IBAction)compareAs:(id)sender
{
	(void)sender;
	[self compareItems:YES];
}

/** "Compare...": the item alone, in the selection window. */
- (IBAction)compareEllipsis:(id)sender
{
	(void)sender;
	NSArray<NSURL *> *items = selectedItems();
	if (items.count > 0 && items.count <= kMaxItems)
		compare(@[ items.firstObject.path ], NO);
}

- (IBAction)selectLeft:(id)sender
{
	(void)sender;
	NSArray<NSURL *> *items = selectedItems();
	if (items.count > 0 && items.count <= kMaxItems)
		setSelection(0, items.firstObject.path);
}

- (IBAction)selectMiddle:(id)sender
{
	(void)sender;
	NSArray<NSURL *> *items = selectedItems();
	if (items.count > 0 && items.count <= kMaxItems)
		setSelection(1, items.firstObject.path);
}

- (IBAction)reselectLeft:(id)sender
{
	(void)sender;
	NSArray<NSURL *> *items = selectedItems();
	if (items.count > 0 && items.count <= kMaxItems)
	{
		setSelection(0, items.firstObject.path);
		setSelection(1, @"");
	}
}

@end
