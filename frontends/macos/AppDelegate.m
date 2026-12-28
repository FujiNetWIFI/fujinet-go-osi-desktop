/*
 * OsiAppDelegate -- the window, the menu bar and the session's lifetime.
 *
 * Keys: every key goes to osisession_key_event with the unshifted keysym of
 * its position, the character it typed and the modifiers; Control is the C1P's
 * CTRL key (OSI_MOD_CTRL) and is never part of an app shortcut. The app's own
 * shortcuts are Command ones, which the menus take before a key reaches the
 * view, plus F1, F9, F11 and F12 (handleAppKey:).
 *
 * Written to the family's AppKit pattern; built and verified on CI only (no
 * Apple toolchain here).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "AppDelegate.h"

#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#import "DisplayView.h"
#import "KeyForward.h"
#import "SettingsWindow.h"
#import "controllers/ControllersWindow.h"
#import "debugger/DebuggerWindow.h"
#import "help/HelpWindow.h"

#include <stdlib.h>
#include <string.h>

#ifndef OSI_VERSION_STRING
#define OSI_VERSION_STRING "unknown"
#endif

#define APP_TITLE @"FujiNet Go OSI"

#define WEBSITE_URL "https://fujinet.online/"
#define ISSUES_URL  "https://github.com/FujiNetWIFI/fujinet-go-osi-desktop/issues"

/* How long a gamepad connect/disconnect or import message stays over the
 * picture. */
#define TOAST_SECONDS 3.0

#define STATUS_H 22.0           /* the status bar under the picture */
#define STATUS_RIGHT_W 380.0    /* its right-hand part */

static NSString *nsstr(const char *s)
{
    NSString *r = s ? [NSString stringWithUTF8String:s] : nil;
    return r ? r : @"";
}

/* The open panels' filters: a type per extension (a dynamic one for an
 * extension nothing has registered, which still matches by extension). */
static NSArray<UTType *> *typesForExtensions(NSArray<NSString *> *exts)
{
    NSMutableArray<UTType *> *types = [NSMutableArray array];
    for (NSString *ext in exts) {
        UTType *t = [UTType typeWithFilenameExtension:ext];
        if (t) [types addObject:t];
    }
    return types;
}

@class OsiAppDelegate;

/* The content view sits between AppKit and the session: it forwards keys
 * and the drop, and leaves the display purely about pixels. */
@interface OsiContentView : NSView
@property (nonatomic) osisession *session;
@property (nonatomic, weak) OsiAppDelegate *owner;
@end

/* The strip under the picture: the window's own colour and a hairline. */
@interface OsiStatusBarView : NSView
@end

@implementation OsiStatusBarView
- (void)drawRect:(NSRect)dirty
{
    (void)dirty;
    [[NSColor windowBackgroundColor] setFill];
    NSRectFill([self bounds]);
    [[NSColor separatorColor] setFill];
    NSRectFill(NSMakeRect(0, NSMaxY([self bounds]) - 1.0, [self bounds].size.width, 1.0));
}
@end

@interface OsiAppDelegate () <NSMenuItemValidation>
- (void)runSysaction:(int)sa;
- (void)loadMediaPaths:(NSArray<NSString *> *)paths;
- (BOOL)handleAppKey:(uint32_t)keysym repeat:(BOOL)repeat;
@end

@implementation OsiContentView

- (BOOL)acceptsFirstResponder { return YES; }

- (void)keyDown:(NSEvent *)e
{
    const NSEventModifierFlags flags = [e modifierFlags];
    /* Cmd shortcuts are the menus'. One no menu claims still arrives here,
     * but AppKit sends no keyUp while Command is down, so forwarding it
     * would leave the machine holding the key. */
    if (flags & NSEventModifierFlagCommand) return;
    const uint32_t ks = OsiKeysymFromEvent(e);
    if (!ks) return;
    const BOOL repeat = [e isARepeat];
    if ([self.owner handleAppKey:ks repeat:repeat]) return;
    osisession_key_event(self.session, ks, OsiUnicodeFromEvent(e), 1, OsiModsFromFlags(flags), repeat ? 1 : 0);
}

- (void)keyUp:(NSEvent *)e
{
    const uint32_t ks = OsiKeysymFromEvent(e);
    if (ks)
        osisession_key_event(self.session, ks, OsiUnicodeFromEvent(e), 0,
                             OsiModsFromFlags([e modifierFlags]), 0);
}

/* Modifier keys arrive as flagsChanged, not keyDown/keyUp; a binding moved
 * onto Shift, Control or Option would otherwise never press. */
- (void)flagsChanged:(NSEvent *)e
{
    int down = 0;
    const uint32_t ks = OsiKeysymFromFlagsChange(e, &down);
    if (ks)
        osisession_key_event(self.session, ks, 0, down, OsiModsFromFlags([e modifierFlags]), 0);
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender
{
    (void)sender;
    return NSDragOperationCopy;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender
{
    NSArray *urls = [[sender draggingPasteboard] readObjectsForClasses:@[[NSURL class]]
        options:@{ NSPasteboardURLReadingFileURLsOnlyKey: @YES }];
    if ([urls count] == 0) return NO;
    NSMutableArray<NSString *> *paths = [NSMutableArray array];
    for (NSURL *u in urls) [paths addObject:[u path]];
    /* after the drag session: what the drop does can be an alert */
    dispatch_async(dispatch_get_main_queue(), ^{ [self.owner loadMediaPaths:paths]; });
    return YES;
}
@end

@implementation OsiAppDelegate {
    osisession *_session;
    const char *_mediaPath;
    NSString *_pendingMedia;     /* a file Finder handed over before launch finished */
    BOOL _launched;
    NSWindow *_window;
    OsiDisplayView *_display;
    id<NSObject> _activity;          /* no App Nap, no timer coalescing while we run */
    OsiContentView *_content;
    NSTimer *_statusTimer;
    NSTimer *_sysactTimer;

    /* the status bar */
    OsiStatusBarView *_statusBar;
    NSTextField *_statusLeft;
    NSTextField *_statusRight;
    NSString *_statusLeftShown;
    NSString *_statusRightShown;

    /* the transient message over the picture */
    NSTextField *_toast;
    unsigned _toastGeneration;
    NSUInteger _toastSerial;

    NSMenuItem *_aspectItem;
    NSMenuItem *_smoothItem;
    NSMenuItem *_typingItem;
    NSMenuItem *_positionalItem;

    /* an open panel with an "All files" choice, while it runs */
    NSOpenPanel *_panel;
    NSArray<UTType *> *_panelTypes;

    OsiSettingsWindow *_settings;
    BOOL _terminating;
    OsiControllersWindow *_controllers;

    NSWindow *_logWindow;
    NSTextView *_logView;
    NSTimer *_logTimer;
}

- (instancetype)initWithSession:(osisession *)session mediaPath:(const char *)mediaPath
{
    self = [super init];
    if (!self) return nil;
    _session = session;
    _mediaPath = mediaPath;
    return self;
}

- (NSString *)lastError
{
    const char *e = osisession_last_error(_session);
    return (e && e[0]) ? nsstr(e) : @"The machine is not running.";
}

- (void)applicationDidFinishLaunching:(NSNotification *)note
{
    (void)note;

    /* An emulator is latency-critical work: App Nap must not throttle the
     * machine thread or coalesce its timers when the window is behind
     * another, and Game Mode (Info.plist) asks the system to favour it. */
    _activity = [[NSProcessInfo processInfo]
        beginActivityWithOptions:(NSActivityUserInitiated | NSActivityLatencyCritical)
                          reason:@"Emulating an Ohio Scientific Challenger 1P"];

    /* 640x480 for the picture (a 4:3 TV shows the area at this shape), and a
     * status bar under it. */
    _window = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, 640, 480 + STATUS_H)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    [_window setTitle:APP_TITLE];
    /* NSWindow's default is to release itself on close, which ARC then does
     * a second time: the window is kept, and closing it quits (below) */
    [_window setReleasedWhenClosed:NO];
    [_window setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
    [_window setContentMinSize:NSMakeSize(320, 240 + STATUS_H)];
    [_window center];

    _content = [[OsiContentView alloc] initWithFrame:[[_window contentView] bounds]];
    _content.session = _session;
    _content.owner = self;
    [_content setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
    [_content registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    /* layer-backed, so the display's layer and the labels over it composite
     * in the order they were added */
    [_content setWantsLayer:YES];

    const NSRect cb = [_content bounds];
    _display = [[OsiDisplayView alloc] initWithSession:_session];
    [_display setFrame:NSMakeRect(0, STATUS_H, cb.size.width, cb.size.height - STATUS_H)];
    [_display setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
    [self applyDisplayShape];
    [_display setSmooth:osisession_get_int(_session, "smooth", 0) != 0];
    [_content addSubview:_display];

    /* The status bar: the FujiNet link and the card's status on the left; the
     * keyboard, tape and paste on the right. */
    _statusBar = [[OsiStatusBarView alloc] initWithFrame:NSMakeRect(0, 0, cb.size.width, STATUS_H)];
    [_statusBar setAutoresizingMask:NSViewWidthSizable | NSViewMaxYMargin];
    const CGFloat leftW = cb.size.width - STATUS_RIGHT_W - 12;
    _statusLeft = [NSTextField labelWithString:@""];
    _statusLeft.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    _statusLeft.lineBreakMode = NSLineBreakByTruncatingTail;
    [_statusLeft setFrame:NSMakeRect(8, 2, leftW > 40 ? leftW : 40, 16)];
    [_statusLeft setAutoresizingMask:NSViewWidthSizable];
    [_statusBar addSubview:_statusLeft];
    _statusRight = [NSTextField labelWithString:@""];
    _statusRight.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    _statusRight.alignment = NSTextAlignmentRight;
    _statusRight.textColor = NSColor.secondaryLabelColor;
    _statusRight.lineBreakMode = NSLineBreakByTruncatingHead;
    [_statusRight setFrame:NSMakeRect(cb.size.width - STATUS_RIGHT_W - 8, 2, STATUS_RIGHT_W, 16)];
    [_statusRight setAutoresizingMask:NSViewMinXMargin];
    [_statusBar addSubview:_statusRight];
    [_content addSubview:_statusBar];

    /* The toast: a label over the top of the picture that fades. */
    _toast = [NSTextField labelWithString:@""];
    _toast.font = [NSFont boldSystemFontOfSize:13];
    _toast.textColor = NSColor.whiteColor;
    _toast.drawsBackground = YES;
    _toast.backgroundColor = [NSColor colorWithWhite:0.0 alpha:0.7];
    _toast.alignment = NSTextAlignmentCenter;
    _toast.alphaValue = 0.0;
    [_toast setFrame:NSMakeRect(0, cb.size.height - 34, cb.size.width, 26)];
    [_toast setAutoresizingMask:NSViewWidthSizable | NSViewMinYMargin];
    [_content addSubview:_toast];

    [_window setContentView:_content];
    OsiSetHelpContext(_window, @"main");
    [self buildMenu];
    [_window makeKeyAndOrderFront:nil];
    [_window makeFirstResponder:_content];
    [_window setDelegate:self];
    [_display updateVisibility];

    __weak OsiAppDelegate *weakSelf = self;
    _controllers = [[OsiControllersWindow alloc] initWithSession:_session
                                                        appKeys:^BOOL(uint32_t ks) {
        return [weakSelf handleAppKey:ks repeat:NO];
    }];

    /* A file from the command line or from Finder is routed as a drop is: it
     * waits for the machine to be up, then a disk goes to the SD folder, a
     * tape plays. */
    NSString *media = _pendingMedia;
    if (!media && _mediaPath)
        media = [[NSFileManager defaultManager] stringWithFileSystemRepresentation:_mediaPath
                                                                            length:strlen(_mediaPath)];
    _pendingMedia = nil;

    osisession_start_opts opts;
    osisession_default_opts(_session, &opts);
    const BOOL started = osisession_start(_session, &opts) == 0;
    [self applyDisplayShape];
    _launched = YES;
    _toastGeneration = osisession_gamepad_generation(_session);
    if (!started) [self alert:@"Could not start" text:[self lastError]];
    if (media) [self loadMediaPaths:@[media]];

    /* The family's launch hooks, for when the app misbehaves before a menu
     * is reachable. */
    if (getenv("OSI_OPEN_CONTROLLERS")) [_controllers toggle];
    if (getenv("OSI_OPEN_DEBUGGER")) [OsiDebuggerWindow showForSession:_session];
    if (getenv("OSI_OPEN_SETTINGS")) [self showSettings:nil];

    /* The timers below run only while the machine's window can be seen: they
     * follow the same notices the display's frame clock does. */
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    for (NSString *name in @[NSWindowDidChangeOcclusionStateNotification, NSWindowDidMiniaturizeNotification,
                             NSWindowDidDeminiaturizeNotification, NSApplicationDidHideNotification,
                             NSApplicationDidUnhideNotification])
        [nc addObserver:self selector:@selector(visibilityChanged:) name:name object:nil];
    [self updateStatus];
    [self updateTimers];
}

/* The picture's shape: the display area the settings name, at the chosen
 * aspect. Called again after every start, which may have changed the area. */
- (void)applyDisplayShape
{
    int area = osisession_get_int(_session, "display_area", OSI_AREA_TV);
    if (area < 0 || area >= OSI_AREA_COUNT) area = OSI_AREA_TV;
    [_display setArea:area squarePixels:osisession_get_int(_session, "aspect", 0) != 0];
}

/* What the 10 Hz timer does: system actions the gamepad thread resolved (it
 * cannot touch AppKit), and gamepads coming and going. */
- (void)sysactTick
{
    int sa;
    while (osisession_sysaction_take(_session, &sa)) [self runSysaction:sa];
    const unsigned gen = osisession_gamepad_generation(_session);
    if (gen != _toastGeneration) {
        _toastGeneration = gen;
        char msg[160];
        if (osisession_gamepad_last_event(_session, msg, sizeof msg) > 0)
            [self showToast:nsstr(msg)];
    }
}

- (BOOL)windowCanBeSeen:(NSWindow *)w
{
    return w && [w isVisible] && ![w isMiniaturized] &&
           ([w occlusionState] & NSWindowOcclusionStateVisible) && ![NSApp isHidden];
}

/* The status and system-action timers, and the console log's, run while their
 * windows can be seen; they catch up once when they start again. */
- (void)updateTimers
{
    const BOOL want = _launched && [self windowCanBeSeen:_window];
    if (want && !_sysactTimer) {
        __weak OsiAppDelegate *weakSelf = self;
        _statusTimer = [NSTimer scheduledTimerWithTimeInterval:0.25 repeats:YES
            block:^(NSTimer *t) { (void)t; [weakSelf updateStatus]; }];
        _statusTimer.tolerance = 0.1;
        _sysactTimer = [NSTimer scheduledTimerWithTimeInterval:0.1 repeats:YES
            block:^(NSTimer *t) { (void)t; [weakSelf sysactTick]; }];
        _sysactTimer.tolerance = 0.05;
        [self updateStatus];
        [self sysactTick];
    } else if (!want && _sysactTimer) {
        [_statusTimer invalidate];
        [_sysactTimer invalidate];
        _statusTimer = nil;
        _sysactTimer = nil;
    }
    [self updateLogTimer];
}

- (void)visibilityChanged:(NSNotification *)note
{
    (void)note;
    [self updateTimers];
}

- (void)showToast:(NSString *)text
{
    if (!text) return;
    _toast.stringValue = text;
    _toast.alphaValue = 1.0;
    const NSUInteger serial = ++_toastSerial;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(TOAST_SECONDS * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        /* a newer message restarts the clock */
        if (serial != self->_toastSerial) return;
        [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
            ctx.duration = 0.5;
            self->_toast.animator.alphaValue = 0.0;
        } completionHandler:nil];
    });
}

/* A power cycle with the settings as they are now (Machine > Power Cycle, the
 * bound key, Preferences closing with a machine option changed). */
- (BOOL)powerCycle
{
    const BOOL ok = osisession_restart(_session) == 0;
    if (!ok) [self alert:@"Could not start" text:[self lastError]];
    /* the display area may have changed with it */
    [self applyDisplayShape];
    [_controllers refresh];
    [self updateStatus];
    return ok;
}

- (void)runSysaction:(int)sa
{
    switch (sa) {
    case OSI_SYSACT_POWER_CYCLE:
        [self powerCycle];
        break;
    case OSI_SYSACT_DEBUG_STOP:
        /* the debugger window attaches, which stops the machine */
        [OsiDebuggerWindow showForSession:_session];
        break;
    default: break;
    }
    [self updateStatus];
}

/* F1, F9, F11 and F12 are the app's, not bindable; then a key bound to a
 * system action. YES when taken. */
- (BOOL)handleAppKey:(uint32_t)ks repeat:(BOOL)repeat
{
    const BOOL own = ks == OSI_KEYSYM_F1 || ks == OSI_KEYSYM_F9 || ks == OSI_KEYSYM_F11 ||
                     ks == OSI_KEYSYM_F12;
    const int sa = own ? -1 : osisession_key_sysaction(_session, ks);
    if (!own && sa < 0) return NO;
    if (repeat) return YES;                  /* taken, and not again */
    if (ks == OSI_KEYSYM_F1) [self openHelp:nil];
    else if (ks == OSI_KEYSYM_F9) [_controllers toggle];
    else if (ks == OSI_KEYSYM_F11) [_window toggleFullScreen:nil];
    else if (ks == OSI_KEYSYM_F12) [OsiDebuggerWindow toggleForSession:_session];
    else [self runSysaction:sa];
    return YES;
}

/* The status bar: the FujiNet link dot and the card's status on the left;
 * SHIFT LOCK, the key mode, the tape and the paste on the right. */
- (void)updateStatus
{
    NSMutableAttributedString *left = [[NSMutableAttributedString alloc] init];
    NSMutableArray<NSString *> *right = [NSMutableArray array];
    NSDictionary *plain = @{ NSFontAttributeName: [NSFont systemFontOfSize:NSFont.smallSystemFontSize],
                             NSForegroundColorAttributeName: NSColor.labelColor };
    if (!osisession_is_running(_session)) {
        [left appendAttributedString:[[NSAttributedString alloc] initWithString:@"Stopped" attributes:plain]];
    } else {
        const int linkUp = osisession_card_link_up(_session);
        if (linkUp >= 0) {
            NSDictionary *dot = @{ NSFontAttributeName: [NSFont systemFontOfSize:NSFont.smallSystemFontSize],
                                   NSForegroundColorAttributeName:
                                       linkUp > 0 ? NSColor.systemGreenColor : NSColor.secondaryLabelColor };
            [left appendAttributedString:[[NSAttributedString alloc]
                initWithString:(linkUp > 0 ? @"● " : @"○ ") attributes:dot]];
        }
        char st[160];
        st[0] = '\0';
        osisession_card_status(_session, st, (int)sizeof st);
        [left appendAttributedString:[[NSAttributedString alloc]
            initWithString:[NSString stringWithFormat:@"FujiNet: %s", st] attributes:plain]];
        if (osisession_is_paused(_session)) [right addObject:@"Paused"];
        if (osisession_shift_lock(_session)) [right addObject:@"SHIFT LOCK"];
        [right addObject:osisession_key_mode(_session) == OSI_KEYMODE_POSITIONAL
            ? @"Positional keys" : @"Typing keys"];
        osi_tape_state tape;
        memset(&tape, 0, sizeof tape);
        osisession_tape_state(_session, &tape);
        if (tape.playing)
            [right addObject:[NSString stringWithFormat:@"Tape: playing %u/%u", tape.pos, tape.len]];
        else if (tape.recording)
            [right addObject:[NSString stringWithFormat:@"Tape: recording %u bytes", tape.recorded]];
        const int pending = osisession_paste_pending(_session);
        if (pending > 0) [right addObject:[NSString stringWithFormat:@"Paste: %d left", pending]];
    }
    /* set only on a change: a label that is rewritten flickers and drops a selection */
    if (![_statusLeftShown isEqualToString:[left string]]) {
        _statusLeftShown = [left string];
        _statusLeft.attributedStringValue = left;
    }
    NSString *rtext = [right componentsJoinedByString:@"  ·  "];
    if (![_statusRightShown isEqualToString:rtext]) {
        _statusRightShown = rtext;
        _statusRight.stringValue = rtext;
    }
    NSString *title = osisession_is_paused(_session) ? APP_TITLE @" — Paused" : APP_TITLE;
    if (![[_window title] isEqualToString:title]) [_window setTitle:title];
}

/* Losing key status with keys held would leave the machine believing they
 * are still down. */
- (void)windowDidResignKey:(NSNotification *)note
{
    if (_session && note.object == _window) osisession_release_all(_session);
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app
{
    (void)app;
    return YES;
}

- (void)applicationWillTerminate:(NSNotification *)note
{
    (void)note;
    _terminating = YES;
    /* Close the windows while the session is alive: AppKit closes them after
     * this returns, and their resign-key / will-close handlers use it. */
    _window.delegate = nil;
    for (NSWindow *w in [[NSApp windows] copy])
        if (w != _window) [w close];
    [_statusTimer invalidate];
    [_sysactTimer invalidate];
    [_logTimer invalidate];
    [_display stop];
    if (_activity) {
        [[NSProcessInfo processInfo] endActivity:_activity];
        _activity = nil;
    }
    osisession_stop(_session);
    osisession_free(_session);
    _session = NULL;
}

- (BOOL)application:(NSApplication *)app openFile:(NSString *)filename
{
    (void)app;
    /* Opening a file from Finder launches the app and delivers the file
     * before applicationDidFinishLaunching:, when there is no machine yet
     * to load it into: hold it until there is. */
    if (!_launched) {
        _pendingMedia = filename;
        return YES;
    }
    [self loadMediaPaths:@[filename]];
    return YES;
}

/* ---- menu ------------------------------------------------------------------------- */

/* A menu item with a Command-based equivalent (mods are added to Command), or
 * none (key @""). Control is never used: it is the C1P's CTRL key. */
- (NSMenuItem *)item:(NSMenu *)menu title:(NSString *)title action:(SEL)sel key:(NSString *)key
                mods:(NSEventModifierFlags)mods
{
    NSMenuItem *it = [menu addItemWithTitle:title action:sel keyEquivalent:key];
    if ([key length]) [it setKeyEquivalentModifierMask:NSEventModifierFlagCommand | mods];
    [it setTarget:self];
    return it;
}

- (NSMenuItem *)item:(NSMenu *)menu title:(NSString *)title action:(SEL)sel key:(NSString *)key
{
    return [self item:menu title:title action:sel key:key mods:0];
}

/* A top-level menu, added to the bar. */
- (NSMenu *)submenu:(NSString *)title of:(NSMenu *)bar
{
    NSMenuItem *holder = [[NSMenuItem alloc] init];
    NSMenu *m = [[NSMenu alloc] initWithTitle:title];
    [holder setSubmenu:m];
    [bar addItem:holder];
    return m;
}

- (void)buildMenu
{
    NSMenu *bar = [[NSMenu alloc] init];

    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    NSMenu *appMenu = [[NSMenu alloc] init];
    [self item:appMenu title:@"About " APP_TITLE action:@selector(showAbout:) key:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [self item:appMenu title:@"Preferences…" action:@selector(showSettings:) key:@","];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Hide " APP_TITLE action:@selector(hide:) keyEquivalent:@"h"];
    NSMenuItem *others = [appMenu addItemWithTitle:@"Hide Others"
                                            action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
    [others setKeyEquivalentModifierMask:NSEventModifierFlagOption | NSEventModifierFlagCommand];
    [appMenu addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Quit " APP_TITLE action:@selector(terminate:) keyEquivalent:@"q"];
    [appItem setSubmenu:appMenu];
    [bar addItem:appItem];

    /* File */
    NSMenu *file = [self submenu:@"File" of:bar];
    [self item:file title:@"Import Disk to SD…" action:@selector(importToSd:) key:@"i"
          mods:NSEventModifierFlagShift];
    [self item:file title:@"Open SD Folder" action:@selector(openSdFolder:) key:@""];
    [file addItem:[NSMenuItem separatorItem]];
    NSMenuItem *tapeItem = [file addItemWithTitle:@"Cassette" action:nil keyEquivalent:@""];
    NSMenu *tape = [[NSMenu alloc] initWithTitle:@"Cassette"];
    [self item:tape title:@"Play Tape…" action:@selector(tapePlay:) key:@""];
    [self item:tape title:@"Record" action:@selector(tapeRecord:) key:@""];
    [self item:tape title:@"Stop" action:@selector(tapeStop:) key:@""];
    [self item:tape title:@"Save Recording…" action:@selector(tapeSave:) key:@""];
    [tapeItem setSubmenu:tape];

    /* Edit */
    NSMenu *edit = [self submenu:@"Edit" of:bar];
    /* copy: and paste: with no target: a text field or the debugger's text in
     * front gets the Command-C and Command-V first; the machine's window,
     * having no text, passes them on to this delegate. */
    [[self item:edit title:@"Copy Screen Text" action:@selector(copy:) key:@"c"] setTarget:nil];
    [[self item:edit title:@"Paste" action:@selector(paste:) key:@"v"] setTarget:nil];
    [self item:edit title:@"Cancel Paste" action:@selector(cancelPaste:) key:@""];

    /* Machine */
    NSMenu *machine = [self submenu:@"Machine" of:bar];
    [self item:machine title:@"Break" action:@selector(breakKey:) key:@""];
    [self item:machine title:@"Power Cycle" action:@selector(powerCycleItem:) key:@"r"
          mods:NSEventModifierFlagShift];
    [machine addItem:[NSMenuItem separatorItem]];
    [self item:machine title:@"Pause" action:@selector(togglePause:) key:@""];
    [self item:machine title:@"SHIFT LOCK" action:@selector(toggleShiftLock:) key:@""];
    [machine addItem:[NSMenuItem separatorItem]];
    _typingItem = [self item:machine title:@"Typing Keys" action:@selector(keyModeTyping:) key:@""];
    _positionalItem = [self item:machine title:@"Positional Keys" action:@selector(keyModePositional:) key:@""];

    /* View */
    NSMenu *view = [self submenu:@"View" of:bar];
    [self item:view title:@"Controllers (F9)" action:@selector(toggleControllers:) key:@"j"];
    [self item:view title:@"Debugger (F12)" action:@selector(toggleDebugger:) key:@"d"];
    [view addItem:[NSMenuItem separatorItem]];
    _aspectItem = [self item:view title:@"TV Shape" action:@selector(toggleAspect:) key:@""];
    [_aspectItem setState:(osisession_get_int(_session, "aspect", 0) == 0 ? NSControlStateValueOn : NSControlStateValueOff)];
    _smoothItem = [self item:view title:@"Smooth Scaling" action:@selector(toggleSmooth:) key:@""];
    [_smoothItem setState:(osisession_get_int(_session, "smooth", 0) ? NSControlStateValueOn : NSControlStateValueOff)];
    /* F11 toggles it too, from the machine's window (handleAppKey:). */
    [self item:view title:@"Enter Full Screen" action:@selector(toggleFullScreen:) key:@"f"
          mods:NSEventModifierFlagShift];

    /* FujiNet */
    NSMenu *fuji = [self submenu:@"FujiNet" of:bar];
    [self item:fuji title:@"Open Web UI" action:@selector(openWebUI:) key:@""];
    [self item:fuji title:@"Console Log" action:@selector(showFujiNetLog:) key:@""];
    [self item:fuji title:@"Restart FujiNet" action:@selector(restartFujiNet:) key:@""];

    /* Window and Help: AppKit fills these in (the window list, the Help
     * search field) once they are registered as such. */
    NSMenu *windows = [self submenu:@"Window" of:bar];
    [windows addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [windows addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [windows addItem:[NSMenuItem separatorItem]];
    [windows addItemWithTitle:@"Bring All to Front" action:@selector(arrangeInFront:) keyEquivalent:@""];

    /* openHelp:, not showHelp: (AppKit's: "Help isn't available") */
    NSMenu *help = [self submenu:@"Help" of:bar];
    [self item:help title:APP_TITLE @" Help (F1)" action:@selector(openHelp:) key:@"?"];
    [help addItem:[NSMenuItem separatorItem]];
    [self item:help title:@"About " APP_TITLE action:@selector(showAbout:) key:@""];

    [NSApp setMainMenu:bar];
    [NSApp setWindowsMenu:windows];
    [NSApp setHelpMenu:help];
    /* the Help menu's search field finds the Help's sections too */
    [NSApp registerUserInterfaceItemSearchHandler:[OsiHelpWindow shared]];
}

/* ---- actions ------------------------------------------------------------------------ */

- (void)alert:(NSString *)title text:(NSString *)text
{
    NSAlert *a = [[NSAlert alloc] init];
    [a setMessageText:title];
    if (text) [a setInformativeText:text];
    [a runModal];
}

- (void)showAbout:(id)sender
{
    (void)sender;
    NSMutableParagraphStyle *para = [[NSMutableParagraphStyle alloc] init];
    para.alignment = NSTextAlignmentCenter;
    NSString *text = @"Ohio Scientific Challenger 1P with a built-in FujiNet card\n\n"
                      WEBSITE_URL "\n"
                      "Report issues: " ISSUES_URL "\n\n"
                      "Licensed under the GNU General Public License, version 3 or later "
                      "(GPL-3.0-or-later).\n\n"
                      "The machine is the Model 600 board with its 6502, the optional "
                      "Model 630 and the FujiNet card on J1, after MAME's Ohio Scientific "
                      "driver. The FujiNet firmware and the card: Thomas Cherryhomes and "
                      "the FujiNet contributors.";
    NSMutableAttributedString *credits = [[NSMutableAttributedString alloc]
        initWithString:text
            attributes:@{ NSFontAttributeName: [NSFont systemFontOfSize:NSFont.smallSystemFontSize],
                          NSForegroundColorAttributeName: NSColor.labelColor,
                          NSParagraphStyleAttributeName: para }];
    /* the two addresses as links */
    for (NSString *url in @[@WEBSITE_URL, @ISSUES_URL]) {
        const NSRange r = [text rangeOfString:url];
        if (r.location != NSNotFound)
            [credits addAttribute:NSLinkAttributeName value:[NSURL URLWithString:url] range:r];
    }
    [NSApp orderFrontStandardAboutPanelWithOptions:@{
        NSAboutPanelOptionApplicationName: APP_TITLE,
        NSAboutPanelOptionApplicationVersion: nsstr(OSI_VERSION_STRING),
        NSAboutPanelOptionVersion: @"",
        NSAboutPanelOptionCredits: credits,
    }];
}

/* Open, a drop, Finder, the command line: a disk image goes to FujiNet's SD
 * folder, a cassette file plays, anything else goes to the SD folder too
 * (osisession_import_media decides). The toast says where each went. */
- (void)loadMediaPaths:(NSArray<NSString *> *)paths
{
    NSMutableArray<NSString *> *said = [NSMutableArray array];
    for (NSString *p in paths) {
        const char *fs = [p fileSystemRepresentation];
        char dest[1024];
        dest[0] = '\0';
        if (osisession_import_media(_session, fs, dest, (int)sizeof dest) != 0) {
            [self alert:@"Import failed" text:[self lastError]];
            continue;
        }
        NSString *name = [(dest[0] ? nsstr(dest) : p) lastPathComponent];
        if (osisession_media_is_tape(fs))
            [said addObject:[NSString stringWithFormat:@"Playing %@ into the cassette port.", name]];
        else if (osisession_media_is_disk(fs))
            [said addObject:[NSString stringWithFormat:@"%@ is on the SD card. Mount it from CONFIG.", name]];
        else
            [said addObject:[NSString stringWithFormat:@"%@ copied to FujiNet's SD folder.", name]];
    }
    if ([said count] == 1) [self showToast:said[0]];
    else if ([said count] > 1)
        [self showToast:[NSString stringWithFormat:@"%lu files imported. Mount disks from CONFIG.",
                         (unsigned long)[said count]]];
    [self updateStatus];
}

/* Runs an open panel as a sheet on the key window (the machine's window if
 * none; a window nobody can see gets the panel alone) and calls done with
 * the chosen paths, after the sheet has gone. */
- (void)runPanel:(NSOpenPanel *)p then:(void (^)(NSArray<NSString *> *paths))done
{
    void (^finish)(NSModalResponse) = ^(NSModalResponse r) {
        self->_panel = nil;
        if (r != NSModalResponseOK) return;
        NSMutableArray<NSString *> *paths = [NSMutableArray array];
        for (NSURL *u in [p URLs]) [paths addObject:[u path]];
        dispatch_async(dispatch_get_main_queue(), ^{ done(paths); });
    };
    NSWindow *host = [NSApp keyWindow];
    if (!host) host = _window;
    if (host && [host isVisible] && ![host isMiniaturized])
        [p beginSheetModalForWindow:host completionHandler:finish];
    else
        finish([p runModal]);
}

/* allName: offer an "All files" choice beside the filter, named so (an
 * accessory: AppKit's panels have no filter menu of their own); nil: the
 * filter alone. helpContext: a Help button in the accessory. */
- (void)pickFiles:(NSString *)title types:(NSArray<NSString *> *)types multiple:(BOOL)multiple
   allFilesBeside:(NSString *)allName help:(NSString *)helpContext
             then:(void (^)(NSArray<NSString *> *paths))done
{
    NSOpenPanel *p = [NSOpenPanel openPanel];
    [p setTitle:title];
    [p setMessage:title];
    [p setAllowsMultipleSelection:multiple];
    _panelTypes = typesForExtensions(types);
    p.allowedContentTypes = _panelTypes;
    NSMutableArray<NSView *> *acc = [NSMutableArray array];
    if (allName) {
        NSPopUpButton *kind = [[NSPopUpButton alloc] init];
        [kind addItemsWithTitles:@[allName, @"All files"]];
        kind.target = self;
        kind.action = @selector(panelKindChanged:);
        [acc addObject:[NSTextField labelWithString:@"Show"]];
        [acc addObject:kind];
    }
    if (helpContext) [acc addObject:OsiHelpButton(helpContext)];
    if ([acc count]) {
        NSStackView *view = [NSStackView stackViewWithViews:acc];
        view.orientation = NSUserInterfaceLayoutOrientationHorizontal;
        view.edgeInsets = NSEdgeInsetsMake(8, 12, 8, 12);
        [view setFrameSize:view.fittingSize];
        p.accessoryView = view;
        p.accessoryViewDisclosed = YES;
    }
    _panel = allName ? p : nil;
    [self runPanel:p then:done];
}

- (void)panelKindChanged:(NSPopUpButton *)sender
{
    /* an empty list allows every file */
    _panel.allowedContentTypes = sender.indexOfSelectedItem == 0 ? _panelTypes : @[];
}

/* File > Import Disk to SD…: .65d, .os5 or a zip of one, any number. */
- (void)importToSd:(id)sender
{
    (void)sender;
    [self pickFiles:@"Import Disk to SD" types:@[@"65d", @"os5", @"zip"] multiple:YES
     allFilesBeside:@"Disk images (.65d .os5 .zip)" help:@"import-sd"
               then:^(NSArray<NSString *> *paths) {
        int done = 0;
        NSString *last = nil;
        for (NSString *path in paths) {
            char dest[1024];
            dest[0] = '\0';
            if (osisession_import_disk_to_sd(self->_session, [path fileSystemRepresentation], dest,
                                             (int)sizeof dest) != 0) {
                [self alert:@"Import failed" text:[self lastError]];
                continue;
            }
            done++;
            last = [nsstr(dest) lastPathComponent];
        }
        if (done == 1)
            [self showToast:[NSString stringWithFormat:@"%@ is on the SD card. Mount it from CONFIG.", last]];
        else if (done > 1)
            [self showToast:[NSString stringWithFormat:@"%d disks are on the SD card. Mount them from CONFIG.", done]];
    }];
}

/* FujiNet's SD folder in Finder. */
- (void)openSdFolder:(id)sender
{
    (void)sender;
    const char *p = osisession_sd_path(_session);
    if (!p || !p[0]) return;
    NSString *dir = nsstr(p);
    [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES
                                               attributes:nil error:nil];
    [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:dir isDirectory:YES]];
}

/* ---- the cassette ------------------------------------------------------------------------ */

- (void)tapePlay:(id)sender
{
    (void)sender;
    [self pickFiles:@"Play Tape" types:@[@"bas", @"lod", @"txt"] multiple:NO
     allFilesBeside:@"Tapes (.bas .lod .txt)" help:@"cassette"
               then:^(NSArray<NSString *> *paths) {
        if ([paths count] == 0) return;
        if (osisession_tape_play(self->_session, [paths[0] fileSystemRepresentation]) != 0)
            [self alert:@"Could not play the tape" text:[self lastError]];
        else
            [self showToast:[NSString stringWithFormat:@"Playing %@. LOAD in BASIC, or L in the monitor.",
                             [paths[0] lastPathComponent]]];
        [self updateStatus];
    }];
}

- (void)tapeRecord:(id)sender
{
    (void)sender;
    osisession_tape_record(_session);
    [self showToast:@"Recording. SAVE in BASIC, then Stop."];
    [self updateStatus];
}

- (void)tapeStop:(id)sender
{
    (void)sender;
    osisession_tape_stop(_session);
    [self updateStatus];
}

- (void)tapeSave:(id)sender
{
    (void)sender;
    NSSavePanel *p = [NSSavePanel savePanel];
    [p setTitle:@"Save Recording"];
    [p setMessage:@"Save what the cassette port recorded as a text file"];
    p.allowedContentTypes = typesForExtensions(@[@"bas", @"txt"]);
    p.allowsOtherFileTypes = YES;
    p.nameFieldStringValue = @"recording.bas";
    void (^finish)(NSModalResponse) = ^(NSModalResponse r) {
        if (r != NSModalResponseOK) return;
        NSString *path = [[p URL] path];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (osisession_tape_save(self->_session, [path fileSystemRepresentation]) != 0)
                [self alert:@"Could not save the recording" text:[self lastError]];
            else
                [self showToast:[NSString stringWithFormat:@"Saved %@.", [path lastPathComponent]]];
            [self updateStatus];
        });
    };
    NSWindow *host = [NSApp keyWindow];
    if (!host) host = _window;
    if (host && [host isVisible] && ![host isMiniaturized])
        [p beginSheetModalForWindow:host completionHandler:finish];
    else
        finish([p runModal]);
}

/* ---- edit ---------------------------------------------------------------------------------- */

- (void)copy:(id)sender
{
    (void)sender;
    static char buf[16384];
    const int n = osisession_screen_text(_session, buf, (int)sizeof buf);
    if (n <= 0) return;
    NSString *text = [[NSString alloc] initWithBytes:buf length:(NSUInteger)n encoding:NSUTF8StringEncoding];
    if (!text) return;
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:text forType:NSPasteboardTypeString];
    [self showToast:@"Screen text copied."];
}

- (void)paste:(id)sender
{
    (void)sender;
    NSString *text = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
    if (![text length]) return;
    const int queued = osisession_paste(_session, text.UTF8String);
    if (queued > 0)
        [self showToast:[NSString stringWithFormat:@"Typing %d characters. Edit > Cancel Paste stops it.", queued]];
    [self updateStatus];
}

- (void)cancelPaste:(id)sender
{
    (void)sender;
    osisession_paste_cancel(_session);
    [self updateStatus];
}

/* ---- the machine ---------------------------------------------------------------------------- */

- (void)togglePause:(id)sender
{
    (void)sender;
    osisession_set_paused(_session, !osisession_is_paused(_session));
    [self updateStatus];
}

/* BREAK: the bound key does the same (it holds the 6502's reset while down). */
- (void)breakKey:(id)sender
{
    (void)sender;
    osisession_break(_session);
}

- (void)powerCycleItem:(id)sender
{
    (void)sender;
    if ([self powerCycle]) [self showToast:@"Power cycled."];
}

/* The latch: each press of the target toggles it. */
- (void)toggleShiftLock:(id)sender
{
    (void)sender;
    osisession_press(_session, OSI_TARGET_SHIFT_LOCK, 1);
    osisession_press(_session, OSI_TARGET_SHIFT_LOCK, 0);
    [self updateStatus];
}

- (void)setKeyMode:(int)mode
{
    osisession_set_key_mode(_session, mode);
    [_settings refreshInput];
    [self updateStatus];
}

- (void)keyModeTyping:(id)sender { (void)sender; [self setKeyMode:OSI_KEYMODE_TYPING]; }
- (void)keyModePositional:(id)sender { (void)sender; [self setKeyMode:OSI_KEYMODE_POSITIONAL]; }

/* "Break (Pause)": the key bound to a target now, if any. */
- (NSString *)title:(NSString *)base forTarget:(int)target
{
    char key[32];
    const osi_binding b = osisession_binding_get(_session, target);
    if (!b.keysym || osisession_keysym_name(b.keysym, key, sizeof key) <= 0) return base;
    return [NSString stringWithFormat:@"%@ (%s)", base, key];
}

/* Items follow the machine's state: checks, radio marks, what can be done now,
 * and the bound keys in the titles (the Controllers panel remaps them). */
- (BOOL)validateMenuItem:(NSMenuItem *)item
{
    const SEL a = [item action];
    const BOOL running = osisession_is_running(_session);
    if (a == @selector(breakKey:)) {
        [item setTitle:[self title:@"Break" forTarget:OSI_TARGET_BREAK]];
        return running;
    }
    if (a == @selector(powerCycleItem:) || a == @selector(restartFujiNet:)) return running;
    if (a == @selector(togglePause:)) {
        [item setState:(osisession_is_paused(_session) ? NSControlStateValueOn : NSControlStateValueOff)];
        return running;
    }
    if (a == @selector(toggleShiftLock:)) {
        [item setState:(osisession_shift_lock(_session) ? NSControlStateValueOn : NSControlStateValueOff)];
        return running;
    }
    if (a == @selector(keyModeTyping:)) {
        [item setState:(osisession_key_mode(_session) == OSI_KEYMODE_TYPING ? NSControlStateValueOn : NSControlStateValueOff)];
        return YES;
    }
    if (a == @selector(keyModePositional:)) {
        [item setState:(osisession_key_mode(_session) == OSI_KEYMODE_POSITIONAL ? NSControlStateValueOn : NSControlStateValueOff)];
        return YES;
    }
    if (a == @selector(copy:) || a == @selector(paste:)) return running;
    if (a == @selector(cancelPaste:)) return osisession_paste_pending(_session) > 0;
    if (a == @selector(tapePlay:) || a == @selector(tapeRecord:) ||
        a == @selector(tapeStop:) || a == @selector(tapeSave:)) {
        osi_tape_state t;
        memset(&t, 0, sizeof t);
        if (running) osisession_tape_state(_session, &t);
        if (a == @selector(tapeRecord:)) return running && !t.recording;
        if (a == @selector(tapeStop:)) return t.playing || t.recording;
        if (a == @selector(tapeSave:)) return running && !t.recording && t.recorded > 0;
        return running;
    }
    return YES;
}

- (void)toggleControllers:(id)sender { (void)sender; [_controllers toggle]; }
- (void)toggleDebugger:(id)sender { (void)sender; [OsiDebuggerWindow toggleForSession:_session]; }

/* aspect 0: the TV's shape (the default); 1: square dots. */
- (void)setAspect:(int)aspect
{
    osisession_set_int(_session, "aspect", aspect);
    [self applyDisplayShape];
    [_aspectItem setState:(aspect == 0 ? NSControlStateValueOn : NSControlStateValueOff)];
    [_settings refreshDisplay];
}

- (void)setSmooth:(BOOL)on
{
    osisession_set_int(_session, "smooth", on ? 1 : 0);
    [_display setSmooth:on];
    [_smoothItem setState:(on ? NSControlStateValueOn : NSControlStateValueOff)];
    [_settings refreshDisplay];
}

- (void)toggleAspect:(id)sender
{
    (void)sender;
    [self setAspect:osisession_get_int(_session, "aspect", 0) == 0 ? 1 : 0];
}

- (void)toggleSmooth:(id)sender
{
    (void)sender;
    [self setSmooth:osisession_get_int(_session, "smooth", 0) == 0];
}

/* ---- settings ------------------------------------------------------------------------------- */

- (void)showSettings:(id)sender
{
    (void)sender;
    if (!_settings) {
        __weak OsiAppDelegate *weakSelf = self;
        _settings = [[OsiSettingsWindow alloc] initWithSession:_session];
        _settings.onDisplay = ^{ [weakSelf settingsPicture]; };
        _settings.onInput = ^{ [weakSelf refreshControllers]; };
        _settings.onControls = ^(BOOL open) { [weakSelf controls:open]; };
        _settings.onKeyMode = ^(int mode) { [weakSelf setKeyMode:mode]; };
        _settings.onWebUI = ^{ [weakSelf openWebUI:nil]; };
        _settings.onRestart = ^{ [weakSelf settingsClosed:YES]; };
        _settings.onClose = ^{ [weakSelf settingsClosed:NO]; };
    }
    [_settings show];
}

/* The picture was changed there: the display and the View menu follow. */
- (void)settingsPicture
{
    [self setAspect:osisession_get_int(_session, "aspect", 0)];
    [self setSmooth:osisession_get_int(_session, "smooth", 0) != 0];
}

- (void)refreshControllers { [_controllers refresh]; }

/* The Settings window's Open Controllers and Reset Controls. */
- (void)controls:(BOOL)open
{
    if (open) {
        if (![_controllers isVisible]) [_controllers toggle];
        return;
    }
    [_controllers refresh];
    [self showToast:@"Default controls restored"];
}

/* ONE power cycle for every machine option changed while the window was
 * open (osisession_restart: it tells a power cycle from a full restart). */
- (void)settingsClosed:(BOOL)needsRestart
{
    if (_terminating) return;
    if (needsRestart && [self powerCycle])
        [self showToast:@"Preferences applied: the C1P was power-cycled."];
    [_controllers refresh];
    [self updateStatus];
}

/* ---- FujiNet -------------------------------------------------------------------------------- */

/* There is no separate FujiNet restart in the session: osisession_restart
 * power-cycles the machine, and does a full restart of FujiNet too when its
 * settings changed. */
- (void)restartFujiNet:(id)sender
{
    (void)sender;
    if ([self powerCycle]) [self showToast:@"FujiNet restarted."];
}

- (void)refreshLog:(NSTimer *)timer
{
    (void)timer;
    static char buf[128 * 1024];
    const int n = osisession_fujinet_copy_log(_session, buf, sizeof buf);
    NSString *text = nil;
    if (n > 0) {
        /* UTF-8, or failing that Latin-1: one stray byte must not blank it */
        text = [[NSString alloc] initWithBytes:buf length:(NSUInteger)n encoding:NSUTF8StringEncoding];
        if (!text) text = [[NSString alloc] initWithBytes:buf length:(NSUInteger)n encoding:NSISOLatin1StringEncoding];
    }
    NSString *shown = text ?: @"(no FujiNet output yet)";
    /* nothing new: leave the text, and the reader's place in it, alone */
    if ([_logView.string isEqualToString:shown]) return;
    NSScrollView *scroll = (NSScrollView *)_logView.enclosingScrollView;
    const BOOL atEnd = !scroll || (NSMaxY(scroll.contentView.documentVisibleRect) >=
                                   NSMaxY(((NSView *)scroll.documentView).frame) - 4.0);
    [_logView setString:shown];
    if (atEnd) [_logView scrollRangeToVisible:NSMakeRange(_logView.string.length, 0)];
}

/* Running while the log window can be seen; one refresh when it starts. */
- (void)updateLogTimer
{
    const BOOL want = [self windowCanBeSeen:_logWindow];
    if (want && !_logTimer) {
        _logTimer = [NSTimer scheduledTimerWithTimeInterval:1.0 target:self
                                                   selector:@selector(refreshLog:) userInfo:nil repeats:YES];
        _logTimer.tolerance = 0.5;
        [self refreshLog:nil];
    } else if (!want && _logTimer) {
        [_logTimer invalidate];
        _logTimer = nil;
    }
}

- (void)windowWillClose:(NSNotification *)note
{
    if (note.object == _logWindow) {
        [_logTimer invalidate];
        _logTimer = nil;
    } else if (note.object == _window) {
        /* the machine's window is the app: with the debugger or Preferences
         * still open, "the last window closed" would never come */
        dispatch_async(dispatch_get_main_queue(), ^{ [NSApp terminate:nil]; });
    }
}

- (void)showFujiNetLog:(id)sender
{
    (void)sender;
    if (osisession_fujinet_external(_session)) {
        [self alert:@"FujiNet is external" text:@"Its console output is in the process that is running it."];
        return;
    }
    if (_logWindow) {
        [_logWindow makeKeyAndOrderFront:nil];
        [self refreshLog:nil];
        [self updateLogTimer];
        return;
    }

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 36, 860, 564)];
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = NO;
    scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    _logView = [[NSTextView alloc] initWithFrame:scroll.bounds];
    _logView.editable = NO;
    _logView.richText = NO;
    _logView.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    _logView.autoresizingMask = NSViewWidthSizable;
    scroll.documentView = _logView;

    _logWindow = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, 860, 600)
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    _logWindow.title = @"FujiNet Console Log";
    _logWindow.releasedWhenClosed = NO;
    _logWindow.delegate = self;
    {
        /* the log over a strip with the Help button */
        NSView *box = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 860, 600)];
        NSButton *help = OsiHelpButton(@"fujilog");
        [help setFrameOrigin:NSMakePoint(10, 6)];
        help.autoresizingMask = NSViewMaxXMargin | NSViewMaxYMargin;
        [box addSubview:scroll];
        [box addSubview:help];
        _logWindow.contentView = box;
    }
    OsiSetHelpContext(_logWindow, @"fujilog");
    [_logWindow center];

    [self refreshLog:nil];
    [_logWindow makeKeyAndOrderFront:nil];
    [self updateLogTimer];
}

/* For the window in front: Preferences' page, the debugger's tab ... */
- (void)openHelp:(id)sender
{
    (void)sender;
    NSWindow *w = [NSApp keyWindow];
    [[OsiHelpWindow shared] showFor:(w ? w : _window)];
}

- (void)openWebUI:(id)sender
{
    (void)sender;
    if (osisession_fujinet_external(_session)) {
        [self alert:@"FujiNet is external" text:@"Use the web UI of the FujiNet instance this app dials."];
        return;
    }
    if (!osisession_fujinet_running(_session)) {
        [self alert:@"FujiNet is not running" text:nil];
        return;
    }
    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:nsstr(osisession_fujinet_webui_url(_session))]];
}
@end
