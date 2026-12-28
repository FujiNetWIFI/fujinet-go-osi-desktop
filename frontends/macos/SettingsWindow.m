/*
 * OsiSettingsWindow -- see SettingsWindow.h.
 *
 * Same keys and defaults as the other frontends' Preferences, so a machine
 * configured in one comes up the same in another. The shape, the smoothing,
 * the volume, the key mode and the joystick a gamepad drives apply at once;
 * every other option is applied by one power cycle when the window closes.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "SettingsWindow.h"

#import "help/HelpWindow.h"

FUJI_SETTINGS_STORE(store, osisession);
FUJI_SETTINGS_PADS(pads, osisession);

@implementation OsiSettingsWindow {
    osisession *_session;
    NSButton *_expander, *_dac;
    NSArray<NSButton *> *_cardBoxes;
    NSPopUpButton *_keyMode;
}

+ (NSArray<NSString *> *)paneNames
{
    return @[ @"Machine", @"Display & Audio", @"Input", @"FujiNet" ];
}

- (instancetype)initWithSession:(osisession *)session
{
    self = [super initWithSession:session store:&store pads:&pads];
    if (!self) return nil;
    _session = session;
    return self;
}

- (NSButton *)helpButton { return OsiHelpButton(nil); }
- (void)setHelpContext:(NSString *)context
{
    /* one Help topic covers both */
    if ([context isEqual:@"prefs/Display & Audio"]) context = @"prefs/Display";
    OsiSetHelpContext(self.window, context);
}
- (void)resetBindings { osisession_bindings_reset(_session); }

- (void)set:(NSString *)key value:(int)value
{
    if ([key isEqual:@"volume"]) {
        osisession_set_volume(_session, value);
        return;
    }
    [super set:key value:value];
    if ([key isEqual:@"machine"] || [key isEqual:@"card"]) [self refreshMachine];
}

/* ---- Machine ------------------------------------------------------------- */

- (void)ramChanged:(NSPopUpButton *)sender
{
    [self set:@"ram_kb" value:sender.indexOfSelectedItem == 0 ? 4 : 8];
}

/* The options that exist on one series only, and the card's DIP switches that
 * mean nothing without the card. */
- (void)refreshMachine
{
    const BOOL series2 = [self get:@"machine" fallback:OSI_MACHINE_C1P_SERIES2] != OSI_MACHINE_C1P_SERIES1;
    _expander.enabled = series2;
    _dac.enabled = !series2;
    for (NSButton *box in _cardBoxes) box.enabled = [self get:@"card" fallback:1] != 0;
}

/* The ROMs the app has built in, with their checksums. */
- (NSString *)romList
{
    NSMutableArray<NSString *> *lines = [NSMutableArray array];
    for (int i = 0; i < osisession_rom_item_count(); i++) {
        const osi_rom_item *item = osisession_rom_item(i);
        if (item) [lines addObject:[NSString stringWithFormat:@"%s: %s, %s, %u bytes, CRC %08X", item->name,
                                    item->file, item->where, (unsigned)item->size, (unsigned)item->crc]];
    }
    return [lines componentsJoinedByString:@"\n"];
}

- (NSView *)buildMachinePane
{
    FujiSettingsForm *form = [self form];
    [form addLabel:@"Machine" control:[self popUp:FujiSettingsCountedNames(osi_machine_name, OSI_MACHINE_COUNT)
                                              key:@"machine" fallback:OSI_MACHINE_C1P_SERIES2]];
    [form addLabel:@"RAM" control:FujiSettingsPopUp(@[ @"4 KB", @"8 KB" ],
        [self get:@"ram_kb" fallback:8] == 4 ? 0 : 1, self, @selector(ramChanged:))];
    [form addLabel:nil control:[self box:@"1.97 MHz speed-up" key:@"cpu_fast" fallback:0]];
    [form addLabel:nil control:[self box:@"BASIC with the garbage-collection fix" key:@"basic_fixed" fallback:0]];
    _expander = [self box:@"Model 630 colour/I/O expander" key:@"has630" fallback:1];
    _dac = [self box:@"Series I sound on the keyboard port" key:@"series1_dac" fallback:0];
    [form addLabel:nil control:_expander];
    [form addLabel:nil control:_dac];
    [form addHeading:@"FujiNet card"];
    [form addLabel:nil control:[self box:@"FujiNet card on J1" key:@"card" fallback:1]];
    _cardBoxes = @[ [self box:@"Card RAM, 24K" key:@"card_ram" fallback:1],
                    [self box:@"Card floppy, drives A and B" key:@"card_floppy" fallback:1],
                    [self box:@"Boot FujiNet at power-on (answer D)" key:@"boot_fujinet" fallback:1] ];
    for (NSButton *box in _cardBoxes) [form addLabel:nil control:box];
    [form beginGroup];
    [form addNote:@"These apply with a power cycle when this window closes."];
    [form addHeading:@"Built-in ROMs"];
    [form addNote:[self romList]];
    return form;
}

/* ---- the others ---------------------------------------------------------- */

- (NSView *)buildDisplayPane
{
    FujiSettingsForm *form = [self form];
    [form addHeading:@"Display"];
    [self addAspects:@[ @"TV shape", @"Square dots" ] key:@"aspect" smooth:@"smooth" into:form];
    [form addNote:@"These apply at once."];
    [form beginGroup];
    [form addLabel:@"Area" control:[self popUp:FujiSettingsCountedNames(osi_area_name, OSI_AREA_COUNT)
                                           key:@"display_area" fallback:OSI_AREA_TV]];
    [form addLabel:@"Phosphor" control:[self popUp:FujiSettingsCountedNames(osi_phosphor_name, OSI_PHOSPHOR_COUNT)
                                               key:@"phosphor" fallback:OSI_PHOSPHOR_WHITE]];
    [form addNote:@"The phosphor colours the picture when no 630 colour is on."];
    [form addNote:@"These apply with a power cycle when this window closes."];
    [form addHeading:@"Audio"];
    [self addVolumeInto:form];
    [form addNote:@"Applies at once."];
    [form addLabel:nil control:[self box:@"Enable audio" key:@"enable_audio" fallback:1]];
    [form addNote:@"Applies with a power cycle when this window closes."];
    return form;
}

- (void)keyModeChanged:(NSPopUpButton *)sender
{
    if (_onKeyMode) _onKeyMode((int)sender.indexOfSelectedItem);
}

- (void)refreshInput
{
    [_keyMode selectItemAtIndex:osisession_key_mode(_session) == OSI_KEYMODE_POSITIONAL ? 1 : 0];
}

- (NSView *)buildInputPane
{
    FujiSettingsForm *form = [self form];
    _keyMode = FujiSettingsPopUp(@[ @"Typing", @"Positional" ], 0, self, @selector(keyModeChanged:));
    [form addLabel:@"Keys" control:_keyMode];
    [form addNote:@"Typing: what you type is what the C1P gets, for BASIC, the monitor and CONFIG. "
                  @"Positional: keys by their place on the C1P's matrix, for games."];
    [form beginGroup];
    [self addPads:@[ @"Automatic", @"Joystick 1", @"Joystick 2" ] label:@"Drives" into:form];
    [form addNote:@"These apply at once."];
    [form beginGroup];
    [form addLabel:nil control:[self box:@"Enable gamepads" key:@"enable_gamepad" fallback:1]];
    [form addNote:@"Applies with a power cycle when this window closes."];
    [form beginGroup];
    [self addControlsInto:form];
    return form;
}

- (NSView *)buildFujiNetPane
{
    FujiSettingsForm *form = [self form];
    [form addLabel:nil control:[self box:@"Enable FujiNet" key:@"enable_fujinet" fallback:1]];
    [form beginGroup];
    [self addExternal:@"127.0.0.1:11528" into:form];
    [form addNote:@"Where the other FujiNet listens: its [BOIP] port."];
    [form beginGroup];
    [form addNote:@"These apply with a power cycle when this window closes."];
    [form beginGroup];
    [self addWebUIInto:form];
    [form beginGroup];
    [self addSdFolder:osisession_sd_path(_session) into:form];
    return form;
}

- (NSView *)buildPane:(NSString *)name
{
    if ([name isEqual:@"Machine"]) return [self buildMachinePane];
    if ([name isEqual:@"Display & Audio"]) return [self buildDisplayPane];
    if ([name isEqual:@"Input"]) return [self buildInputPane];
    return [self buildFujiNetPane];
}

- (void)panesBuilt
{
    [super panesBuilt];
    [self refreshMachine];
    [self refreshInput];
}
@end
