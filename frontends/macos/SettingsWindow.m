/*
 * OsiSettingsWindow -- see the header.
 *
 * Same keys and defaults as the other frontends' Preferences, so a machine
 * configured in one comes up the same in another. The aspect, smooth scaling,
 * the volume and the key mode apply live; every other option (the machine,
 * its RAM and options, the card, the display area and phosphor, audio,
 * gamepads, FujiNet) is applied by ONE osisession_restart when the window
 * closes, which the app does when told the window closed with changes. The
 * key and gamepad bindings are edited in the Controllers window (Map).
 *
 * Written to the family's AppKit pattern; built and verified on CI only (no
 * Apple toolchain here).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "SettingsWindow.h"

#import "help/HelpWindow.h"

#include <string.h>

#define WINDOW_W 640.0
#define WINDOW_H 600.0
#define NUM_PAGES 4

/* The Help topic of each page, in tab order. */
static NSString *const kPageContexts[NUM_PAGES] = {
    @"prefs/Machine", @"prefs/Display", @"prefs/Input", @"prefs/FujiNet"
};

static NSString *nsstr(const char *s)
{
    NSString *r = s ? [NSString stringWithUTF8String:s] : nil;
    return r ? r : @"";
}

@implementation OsiSettingsWindow {
    osisession *_session;
    __weak id<OsiSettingsDelegate> _delegate;
    NSWindow *_window;
    BOOL _dirty;                 /* an option changed that a power cycle applies */

    NSPopUpButton *_machinePopup, *_ramPopup;
    NSButton *_box630, *_boxDac, *_boxCard, *_boxCardRam, *_boxCardFloppy, *_boxBoot;
    NSPopUpButton *_areaPopup, *_phosphorPopup;
    NSPopUpButton *_aspectPopup;
    NSButton *_smoothBox;
    NSPopUpButton *_keyModePopup;
    NSPopUpButton *_padList, *_padPort;
    NSTextField *_webUiLabel, *_externalField;
    NSTimer *_padTimer;
    unsigned _padGeneration;
}

- (instancetype)initWithSession:(osisession *)session delegate:(id<OsiSettingsDelegate>)delegate
{
    self = [super init];
    if (!self) return nil;
    _session = session;
    _delegate = delegate;
    return self;
}

- (void)dealloc
{
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [_padTimer invalidate];
}

/* ---- small builders ----------------------------------------------------------------- */

- (NSTextField *)label:(NSString *)text
{
    return [NSTextField labelWithString:text];
}

- (NSTextField *)heading:(NSString *)text
{
    NSTextField *l = [NSTextField labelWithString:text];
    l.font = [NSFont boldSystemFontOfSize:NSFont.systemFontSize];
    return l;
}

- (NSTextField *)note:(NSString *)text
{
    NSTextField *n = [NSTextField wrappingLabelWithString:text];
    n.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    n.textColor = NSColor.secondaryLabelColor;
    n.preferredMaxLayoutWidth = 400;
    return n;
}

- (NSButton *)checkBoxForKey:(const char *)key title:(NSString *)title fallback:(int)def
{
    NSButton *box = [NSButton checkboxWithTitle:title target:self action:@selector(settingChanged:)];
    box.state = osisession_get_int(_session, key, def) ? NSControlStateValueOn : NSControlStateValueOff;
    box.identifier = nsstr(key);
    return box;
}

/* A popup over the strings, its identifier the key it sets. */
- (NSPopUpButton *)popupForKey:(const char *)key items:(NSArray<NSString *> *)items
{
    NSPopUpButton *p = [[NSPopUpButton alloc] init];
    for (NSString *t in items) [[p menu] addItemWithTitle:t action:nil keyEquivalent:@""];
    p.identifier = nsstr(key);
    p.target = self;
    p.action = @selector(popupChanged:);
    return p;
}

/* A page: a two-column grid (labels trailing, controls leading) at the top
 * left of a plain view, preceded by any extra views stacked above it, and the
 * page's Help button at the bottom left. */
- (NSView *)pageWithRows:(NSArray<NSArray<NSView *> *> *)rows extras:(NSArray<NSView *> *)extras
                    help:(NSString *)context
{
    NSGridView *grid = [NSGridView gridViewWithViews:rows];
    grid.rowSpacing = 8;
    grid.columnSpacing = 12;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;

    NSMutableArray<NSView *> *views = [NSMutableArray array];
    [views addObject:grid];
    for (NSView *v in extras) [views addObject:v];
    NSStackView *stack = [NSStackView stackViewWithViews:views];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 12;
    stack.translatesAutoresizingMaskIntoConstraints = NO;

    NSView *holder = [[NSView alloc] init];
    [holder addSubview:stack];
    [stack.leadingAnchor constraintEqualToAnchor:holder.leadingAnchor constant:20].active = YES;
    [stack.topAnchor constraintEqualToAnchor:holder.topAnchor constant:20].active = YES;

    NSButton *help = OsiHelpButton(context);
    help.translatesAutoresizingMaskIntoConstraints = NO;
    [holder addSubview:help];
    [help.leadingAnchor constraintEqualToAnchor:holder.leadingAnchor constant:20].active = YES;
    [help.bottomAnchor constraintEqualToAnchor:holder.bottomAnchor constant:-16].active = YES;
    return holder;
}

/* ---- the machine ---------------------------------------------------------------------- */

- (int)currentMachine
{
    const int m = osisession_get_int(_session, "machine", OSI_MACHINE_C1P_SERIES2);
    return m >= 0 && m < OSI_MACHINE_COUNT ? m : OSI_MACHINE_C1P_SERIES2;
}

/* The options that exist on one series only, and the card's DIP switches
 * that mean nothing without the card. */
- (void)syncMachineChoices
{
    const BOOL series2 = [self currentMachine] == OSI_MACHINE_C1P_SERIES2;
    _box630.enabled = series2;
    _boxDac.enabled = !series2;
    const BOOL card = osisession_get_int(_session, "card", 1) != 0;
    _boxCardRam.enabled = card;
    _boxCardFloppy.enabled = card;
    _boxBoot.enabled = card;
}

- (NSView *)machinePage
{
    NSMutableArray<NSString *> *names = [NSMutableArray array];
    for (int i = 0; i < OSI_MACHINE_COUNT; i++) [names addObject:nsstr(osi_machine_name(i))];
    _machinePopup = [self popupForKey:"machine" items:names];
    [_machinePopup selectItemAtIndex:[self currentMachine]];

    _ramPopup = [self popupForKey:"ram_kb" items:@[@"4 KB", @"8 KB"]];
    [_ramPopup selectItemAtIndex:osisession_get_int(_session, "ram_kb", 8) == 4 ? 0 : 1];

    _box630 = [self checkBoxForKey:"has630" title:@"Model 630 colour/I/O expander" fallback:1];
    _boxDac = [self checkBoxForKey:"series1_dac" title:@"Series I sound on the keyboard port" fallback:0];
    _boxCard = [self checkBoxForKey:"card" title:@"FujiNet card on J1" fallback:1];
    _boxCardRam = [self checkBoxForKey:"card_ram" title:@"Card RAM, 24K" fallback:1];
    _boxCardFloppy = [self checkBoxForKey:"card_floppy" title:@"Card floppy, drives A and B" fallback:1];
    _boxBoot = [self checkBoxForKey:"boot_fujinet" title:@"Boot FujiNet at power-on (answer D)" fallback:1];
    [self syncMachineChoices];

    /* the built-in ROMs, read-only */
    NSMutableString *roms = [NSMutableString string];
    for (int i = 0; i < osisession_rom_item_count(); i++) {
        const osi_rom_item *item = osisession_rom_item(i);
        if (!item) continue;
        [roms appendFormat:@"%@\n    %@   %@   %u bytes   CRC %08X\n", nsstr(item->name), nsstr(item->file),
                           nsstr(item->where), (unsigned)item->size, (unsigned)item->crc];
    }
    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 580, 130)];
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    NSTextView *tv = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 560, 130)];
    tv.editable = NO;
    tv.richText = NO;
    tv.font = [NSFont monospacedSystemFontOfSize:10.5 weight:NSFontWeightRegular];
    tv.string = roms;
    tv.autoresizingMask = NSViewWidthSizable;
    scroll.documentView = tv;
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    [scroll.widthAnchor constraintEqualToConstant:580].active = YES;
    [scroll.heightAnchor constraintEqualToConstant:130].active = YES;

    NSArray<NSArray<NSView *> *> *rows = @[
        @[ [self heading:@"Machine"], [self note:@"applied with one power cycle when this window closes"] ],
        @[ [self label:@"Machine"], _machinePopup ],
        @[ [self label:@"RAM"], _ramPopup ],
        @[ [self label:@""], [self checkBoxForKey:"cpu_fast" title:@"1.97 MHz speed-up" fallback:0] ],
        @[ [self label:@""], [self checkBoxForKey:"basic_fixed" title:@"BASIC with the garbage-collection fix" fallback:0] ],
        @[ [self label:@""], _box630 ],
        @[ [self label:@""], _boxDac ],
        @[ [self heading:@"FujiNet card"], [self label:@""] ],
        @[ [self label:@""], _boxCard ],
        @[ [self label:@""], _boxCardRam ],
        @[ [self label:@""], _boxCardFloppy ],
        @[ [self label:@""], _boxBoot ],
        @[ [self heading:@"Built-in ROMs"], [self label:@""] ],
    ];
    return [self pageWithRows:rows extras:@[scroll] help:kPageContexts[0]];
}

/* ---- display and audio ---------------------------------------------------------------------- */

- (void)syncDisplay
{
    [_aspectPopup selectItemAtIndex:(osisession_get_int(_session, "aspect", 0) ? 1 : 0)];
    _smoothBox.state = osisession_get_int(_session, "smooth", 0) ? NSControlStateValueOn : NSControlStateValueOff;
}

- (void)syncInput
{
    [_keyModePopup selectItemAtIndex:(osisession_key_mode(_session) == OSI_KEYMODE_POSITIONAL ? 1 : 0)];
}

- (void)volumeChanged:(NSSlider *)sender
{
    osisession_set_volume(_session, (int)sender.integerValue);
}

- (NSView *)displayPage
{
    NSMutableArray<NSString *> *areas = [NSMutableArray array];
    for (int i = 0; i < OSI_AREA_COUNT; i++) [areas addObject:nsstr(osi_area_name(i))];
    _areaPopup = [self popupForKey:"display_area" items:areas];
    int area = osisession_get_int(_session, "display_area", OSI_AREA_TV);
    if (area < 0 || area >= OSI_AREA_COUNT) area = OSI_AREA_TV;
    [_areaPopup selectItemAtIndex:area];

    NSMutableArray<NSString *> *phosphors = [NSMutableArray array];
    for (int i = 0; i < OSI_PHOSPHOR_COUNT; i++) [phosphors addObject:nsstr(osi_phosphor_name(i))];
    _phosphorPopup = [self popupForKey:"phosphor" items:phosphors];
    int ph = osisession_get_int(_session, "phosphor", OSI_PHOSPHOR_WHITE);
    if (ph < 0 || ph >= OSI_PHOSPHOR_COUNT) ph = OSI_PHOSPHOR_WHITE;
    [_phosphorPopup selectItemAtIndex:ph];

    _aspectPopup = [self popupForKey:"aspect" items:@[@"TV shape", @"Square dots"]];
    _smoothBox = [self checkBoxForKey:"smooth" title:@"Smooth scaling" fallback:0];
    [self syncDisplay];

    NSSlider *volume = [NSSlider sliderWithValue:osisession_get_int(_session, "volume", 100)
                                        minValue:0 maxValue:100 target:self action:@selector(volumeChanged:)];
    [volume.widthAnchor constraintEqualToConstant:220].active = YES;

    NSArray<NSArray<NSView *> *> *rows = @[
        @[ [self heading:@"Display"], [self note:@"the shape and smoothing apply at once; the area and phosphor with the power cycle"] ],
        @[ [self label:@"Area"], _areaPopup ],
        @[ [self label:@"Phosphor"], _phosphorPopup ],
        @[ [self label:@""], [self note:@"The phosphor colours the picture when no 630 colour is on."] ],
        @[ [self label:@"Shape"], _aspectPopup ],
        @[ [self label:@""], _smoothBox ],
        @[ [self heading:@"Audio"], [self note:@"the volume applies immediately; audio on/off with the power cycle"] ],
        @[ [self label:@""], [self checkBoxForKey:"enable_audio" title:@"Enable audio" fallback:1] ],
        @[ [self label:@"Volume"], volume ],
    ];
    return [self pageWithRows:rows extras:@[] help:kPageContexts[1]];
}

/* ---- input ------------------------------------------------------------------------------------ */

- (void)refreshPadList
{
    const NSInteger sel = _padList.indexOfSelectedItem;
    [_padList removeAllItems];
    const int n = osisession_gamepad_count(_session);
    if (n == 0) [[_padList menu] addItemWithTitle:@"(no gamepads connected)" action:nil keyEquivalent:@""];
    for (int i = 0; i < n; i++) {
        char name[128];
        name[0] = '\0';
        const int eff = osisession_gamepad_effective_port(_session, i);
        osisession_gamepad_name(_session, i, name, (int)sizeof name);
        /* through the menu: a button's own addItemWithTitle: drops an earlier
         * item of the same title, and two pads can share a name */
        [[_padList menu] addItemWithTitle:(eff >= 0
            ? [NSString stringWithFormat:@"%d: %s  [joystick %d]", i + 1, name, eff + 1]
            : [NSString stringWithFormat:@"%d: %s  [unused]", i + 1, name])
                                   action:nil keyEquivalent:@""];
    }
    if (sel >= 0 && sel < n) [_padList selectItemAtIndex:sel];
    [self padSelected:nil];
}

- (void)padSelected:(id)sender
{
    (void)sender;
    const NSInteger sel = _padList.indexOfSelectedItem;
    const BOOL have = sel >= 0 && sel < osisession_gamepad_count(_session);
    _padPort.enabled = have;
    if (have) [_padPort selectItemAtIndex:osisession_gamepad_assignment(_session, (int)sel) + 1];
}

- (void)padPortChanged:(id)sender
{
    (void)sender;
    const NSInteger sel = _padList.indexOfSelectedItem;
    if (sel >= 0 && sel < osisession_gamepad_count(_session))
        osisession_gamepad_assign(_session, (int)sel, (int)_padPort.indexOfSelectedItem - 1);
    [self refreshPadList];
}

- (void)resetControls:(id)sender
{
    (void)sender;
    osisession_bindings_reset(_session);
}

- (NSView *)inputPage
{
    _keyModePopup = [self popupForKey:"key_mode" items:@[@"Typing", @"Positional"]];
    [self syncInput];

    _padList = [[NSPopUpButton alloc] init];
    _padList.target = self;
    _padList.action = @selector(padSelected:);
    _padPort = [[NSPopUpButton alloc] init];
    [_padPort addItemsWithTitles:@[@"Automatic", @"Joystick 1", @"Joystick 2"]];
    _padPort.target = self;
    _padPort.action = @selector(padPortChanged:);
    NSStackView *padRow = [NSStackView stackViewWithViews:@[_padList, _padPort]];
    padRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;

    NSButton *reset = [NSButton buttonWithTitle:@"Reset Controls" target:self action:@selector(resetControls:)];

    NSArray<NSArray<NSView *> *> *rows = @[
        @[ [self heading:@"Keyboard"], [self note:@"applied immediately"] ],
        @[ [self label:@"Keys"], _keyModePopup ],
        @[ [self label:@""], [self note:@"Typing: what you type is what the C1P gets, for BASIC, the monitor and CONFIG. "
                                         @"Positional: keys by their place on the C1P's matrix, held as long as "
                                         @"the key is, for games."] ],
        @[ [self heading:@"Gamepads"], [self note:@"gamepads on/off applies with the power cycle"] ],
        @[ [self label:@""], [self checkBoxForKey:"enable_gamepad" title:@"Enable gamepads" fallback:1] ],
        @[ [self label:@"Gamepads"], padRow ],
        @[ [self label:@"Controls"], reset ],
        @[ [self label:@""], [self note:@"Keys and gamepad buttons are re-mapped in the Controllers window "
                                         @"(View ▸ Controllers, F9): click Map, choose a control, then "
                                         @"press the key or the gamepad button. Reset Controls puts the "
                                         @"defaults back."] ],
    ];
    return [self pageWithRows:rows extras:@[] help:kPageContexts[2]];
}

/* ---- FujiNet -------------------------------------------------------------------------------- */

/* The external-FujiNet address field: valid text (or none, meaning
 * 127.0.0.1:11528) is saved; anything else is shown in red and not saved. */
- (void)externalAddrChanged:(id)sender
{
    NSTextField *field = sender;
    NSString *text = [field.stringValue
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    char host[64];
    int port;
    if (text.length && osisession_parse_hostport(text.UTF8String, host, (int)sizeof host, &port) != 0) {
        field.textColor = NSColor.systemRedColor;
        return;
    }
    field.textColor = NSColor.controlTextColor;
    osisession_set_str(_session, "fujinet_external_addr", text.UTF8String);
    _dirty = YES;
}

- (void)openWebUI:(id)sender
{
    (void)sender;
    [_delegate settingsOpenWebUI];
}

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

- (void)refreshWebUi
{
    if (!_webUiLabel) return;
    const char *url = osisession_fujinet_webui_url(_session);
    _webUiLabel.stringValue = osisession_fujinet_external(_session)
        ? @"(FujiNet is external)"
        : (osisession_fujinet_running(_session) && url && url[0])
            ? nsstr(url) : @"(FujiNet is not running)";
}

- (NSView *)fujinetPage
{
    _externalField = [NSTextField textFieldWithString:nsstr(osisession_get_str(_session, "fujinet_external_addr", ""))];
    _externalField.placeholderString = [NSString stringWithFormat:@"127.0.0.1:%d", OSISESSION_BOIP_PORT];
    [_externalField.widthAnchor constraintEqualToConstant:240].active = YES;
    _externalField.enabled = osisession_get_int(_session, "fujinet_external", 0) != 0;
    _externalField.target = self;
    _externalField.action = @selector(externalAddrChanged:);
    [_externalField.cell setSendsActionOnEndEditing:YES];

    _webUiLabel = [self label:@""];
    _webUiLabel.selectable = YES;
    NSButton *open = [NSButton buttonWithTitle:@"Open" target:self action:@selector(openWebUI:)];
    NSStackView *webUiRow = [NSStackView stackViewWithViews:@[_webUiLabel, open]];
    webUiRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;

    NSTextField *sdPath = [self label:nsstr(osisession_sd_path(_session))];
    sdPath.selectable = YES;
    sdPath.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [sdPath.widthAnchor constraintLessThanOrEqualToConstant:360].active = YES;
    NSButton *openSd = [NSButton buttonWithTitle:@"Open" target:self action:@selector(openSdFolder:)];
    NSStackView *sdRow = [NSStackView stackViewWithViews:@[sdPath, openSd]];
    sdRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;

    NSArray<NSArray<NSView *> *> *rows = @[
        @[ [self heading:@"FujiNet"], [self note:@"applied by power-cycling when this window closes"] ],
        @[ [self label:@""], [self checkBoxForKey:"enable_fujinet" title:@"Enable FujiNet" fallback:1] ],
        @[ [self label:@""], [self checkBoxForKey:"fujinet_external" title:@"Use external FujiNet" fallback:0] ],
        @[ [self label:@"Address"], _externalField ],
        @[ [self label:@"Web UI"], webUiRow ],
        @[ [self label:@"SD folder"], sdRow ],
    ];
    return [self pageWithRows:rows extras:@[] help:kPageContexts[3]];
}

/* ---- the window --------------------------------------------------------------------------------- */

- (void)refresh
{
    if (!_window) return;
    [self refreshWebUi];
}

/* Hot-plugged gamepads, twice a second, while the window can be seen. */
- (void)updatePadTimer
{
    const BOOL want = _window && [_window isVisible] && ![_window isMiniaturized] &&
                      ([_window occlusionState] & NSWindowOcclusionStateVisible);
    if (want && !_padTimer) {
        _padGeneration = osisession_gamepad_generation(_session);
        [self refreshPadList];
        __weak OsiSettingsWindow *weakSelf = self;
        _padTimer = [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer *t) {
            (void)t;
            OsiSettingsWindow *s = weakSelf;
            if (!s) return;
            const unsigned gen = osisession_gamepad_generation(s->_session);
            if (gen != s->_padGeneration) {
                s->_padGeneration = gen;
                [s refreshPadList];
            }
        }];
        _padTimer.tolerance = 0.25;
    } else if (!want && _padTimer) {
        [_padTimer invalidate];
        _padTimer = nil;
    }
}

- (void)visibilityChanged:(NSNotification *)note
{
    (void)note;
    [self updatePadTimer];
}

/* A popup. The shape and the key mode apply at once; every other option
 * takes a power cycle, when the window closes. */
- (void)popupChanged:(NSPopUpButton *)sender
{
    const char *key = [sender.identifier UTF8String];
    const int sel = (int)sender.indexOfSelectedItem;
    if (sel < 0) return;
    if (!strcmp(key, "aspect")) {
        [_delegate settingsSetAspect:sel];
        return;
    }
    if (!strcmp(key, "key_mode")) {
        [_delegate settingsSetKeyMode:sel];
        return;
    }
    if (!strcmp(key, "ram_kb")) osisession_set_int(_session, key, sel == 0 ? 4 : 8);
    else osisession_set_int(_session, key, sel);
    _dirty = YES;
    if (!strcmp(key, "machine")) [self syncMachineChoices];
}

/* A checkbox. Smooth scaling applies at once; every other option takes a
 * power cycle, when the window closes. */
- (void)settingChanged:(id)sender
{
    NSButton *box = sender;
    const char *key = [box.identifier UTF8String];
    const int value = box.state == NSControlStateValueOn ? 1 : 0;

    if (!strcmp(key, "smooth")) {
        [_delegate settingsSetSmooth:value != 0];
        return;
    }
    osisession_set_int(_session, key, value);
    _dirty = YES;
    if (!strcmp(key, "fujinet_external")) _externalField.enabled = value != 0;
    if (!strcmp(key, "card")) [self syncMachineChoices];
}

/* The Help button and Command+? open the page being shown. */
- (void)tabView:(NSTabView *)tabView didSelectTabViewItem:(NSTabViewItem *)item
{
    const NSInteger i = [tabView indexOfTabViewItem:item];
    if (i >= 0 && i < NUM_PAGES) OsiSetHelpContext(_window, kPageContexts[i]);
}

- (void)show
{
    if (!_window) {
        NSTabView *tabs = [[NSTabView alloc] initWithFrame:NSMakeRect(0, 0, WINDOW_W, WINDOW_H)];
        NSArray *pages = @[ @[@"Machine", [self machinePage]],
                            @[@"Display & Audio", [self displayPage]],
                            @[@"Input", [self inputPage]], @[@"FujiNet", [self fujinetPage]] ];
        for (NSArray *page in pages) {
            NSTabViewItem *item = [[NSTabViewItem alloc] initWithIdentifier:page[0]];
            item.label = page[0];
            item.view = page[1];
            [tabs addTabViewItem:item];
        }
        tabs.delegate = self;
        _window = [[NSWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, WINDOW_W, WINDOW_H)
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        _window.title = @"Preferences";
        _window.releasedWhenClosed = NO;
        _window.delegate = self;
        _window.contentView = tabs;
        OsiSetHelpContext(_window, kPageContexts[0]);
        [_window center];
        for (NSString *name in @[NSWindowDidChangeOcclusionStateNotification,
                                 NSWindowDidMiniaturizeNotification, NSWindowDidDeminiaturizeNotification])
            [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(visibilityChanged:)
                                                         name:name object:_window];
    }
    [self refresh];
    [self refreshPadList];
    [_window makeKeyAndOrderFront:nil];
    [self updatePadTimer];
}

- (void)windowWillClose:(NSNotification *)note
{
    if (note.object != _window) return;
    [_window makeFirstResponder:nil];   /* commit a field edit */
    [_padTimer invalidate];
    _padTimer = nil;
    const BOOL dirty = _dirty;
    _dirty = NO;
    [_delegate settingsClosed:dirty];
}
@end
