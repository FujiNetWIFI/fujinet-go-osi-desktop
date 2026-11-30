/*
 * KeyForward -- see the header.
 *
 * Written to the family's AppKit pattern; built and verified on CI only (no
 * Apple toolchain here).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#import "KeyForward.h"

#import <Carbon/Carbon.h>   /* kVK_* virtual key codes */

#include "osisession.h"

uint32_t OsiKeysymFromEvent(NSEvent *event)
{
    const uint32_t ks = osisession_keysym_from_macos_keycode([event keyCode]);
    if (ks) return ks;

    switch ([event keyCode]) {
    case kVK_UpArrow:    return OSI_KEYSYM_UP;
    case kVK_DownArrow:  return OSI_KEYSYM_DOWN;
    case kVK_LeftArrow:  return OSI_KEYSYM_LEFT;
    case kVK_RightArrow: return OSI_KEYSYM_RIGHT;
    case kVK_Tab:        return OSI_KEYSYM_TAB;
    case kVK_Escape:     return OSI_KEYSYM_ESCAPE;
    case kVK_Return:     return OSI_KEYSYM_RETURN;
    case kVK_Space:      return OSI_KEYSYM_SPACE;
    case kVK_Delete:     return OSI_KEYSYM_BACKSPACE;
    default: break;
    }

    /* Anything the table does not know: the character typed. */
    NSString *chars = [event charactersIgnoringModifiers];
    if ([chars length] == 1) {
        const unichar c = [chars characterAtIndex:0];
        if (c >= 0x20 && c <= 0x7e) {
            if (c >= 'A' && c <= 'Z') return (uint32_t)(c - 'A' + 'a');
            return (uint32_t)c;
        }
        if (c >= NSF1FunctionKey && c <= NSF12FunctionKey)
            return OSI_KEYSYM_F1 + (uint32_t)(c - NSF1FunctionKey);
    }
    return 0;
}

/* The device-dependent bits of an event's modifier flags, one per side (IOKit's
 * NX_DEVICE*KEYMASK): the pair's own flag stays set while either side is held,
 * so a release of one with the other down would read as a press. */
#define OSI_DEV_LCTL   0x00000001UL
#define OSI_DEV_LSHIFT 0x00000002UL
#define OSI_DEV_RSHIFT 0x00000004UL
#define OSI_DEV_LALT   0x00000020UL
#define OSI_DEV_RALT   0x00000040UL
#define OSI_DEV_RCTL   0x00002000UL
#define OSI_DEV_ANY    (OSI_DEV_LCTL | OSI_DEV_LSHIFT | OSI_DEV_RSHIFT | OSI_DEV_LALT | OSI_DEV_RALT | OSI_DEV_RCTL)

/* Whether a modifier key is down: its group flag is set and, when the event
 * carries the per-side bits (a synthetic one may not), its own bit is. */
static int modifierDown(NSUInteger flags, NSUInteger group, NSUInteger side)
{
    if (!(flags & group)) return 0;
    if (!(flags & OSI_DEV_ANY)) return 1;
    return (flags & side) != 0;
}

/* Modifier keys arrive as flagsChanged, not keyDown/keyUp. The key code
 * says which key; its flag says whether it went down. */
uint32_t OsiKeysymFromFlagsChange(NSEvent *event, int *down)
{
    const NSUInteger f = (NSUInteger)[event modifierFlags];
    switch ([event keyCode]) {
    case kVK_Shift:        *down = modifierDown(f, NSEventModifierFlagShift, OSI_DEV_LSHIFT);   return OSI_KEYSYM_LSHIFT;
    case kVK_RightShift:   *down = modifierDown(f, NSEventModifierFlagShift, OSI_DEV_RSHIFT);   return OSI_KEYSYM_RSHIFT;
    case kVK_Control:      *down = modifierDown(f, NSEventModifierFlagControl, OSI_DEV_LCTL);   return OSI_KEYSYM_LCTRL;
    case kVK_RightControl: *down = modifierDown(f, NSEventModifierFlagControl, OSI_DEV_RCTL);   return OSI_KEYSYM_RCTRL;
    /* Option is where a Mac keyboard puts the key a PC calls Alt; a binding
     * can sit on it like on Shift and Control. */
    case kVK_Option:       *down = modifierDown(f, NSEventModifierFlagOption, OSI_DEV_LALT);   return OSI_KEYSYM_LALT;
    case kVK_RightOption:  *down = modifierDown(f, NSEventModifierFlagOption, OSI_DEV_RALT);   return OSI_KEYSYM_RALT;
    default: *down = 0; return 0;
    }
}

unsigned OsiModsFromFlags(NSEventModifierFlags flags)
{
    unsigned m = 0;
    if (flags & NSEventModifierFlagShift)   m |= OSI_MOD_SHIFT;
    if (flags & NSEventModifierFlagControl) m |= OSI_MOD_CTRL;
    if (flags & NSEventModifierFlagOption)  m |= OSI_MOD_ALT;
    if (flags & NSEventModifierFlagCommand) m |= OSI_MOD_META;
    return m;
}

uint32_t OsiUnicodeFromEvent(NSEvent *event)
{
    if ([event type] != NSEventTypeKeyDown && [event type] != NSEventTypeKeyUp) return 0;
    NSString *chars = [event characters];
    if ([event modifierFlags] & NSEventModifierFlagControl) {
        /* Control turns a letter into a control code: ask for the key's own */
        if ([chars length] == 1 && [chars characterAtIndex:0] < 0x20)
            chars = [event charactersIgnoringModifiers];
    }
    if ([chars length] == 0) return 0;
    const unichar c = [chars characterAtIndex:0];
    if (c < 0x20 || c == 0x7f) return 0;                 /* control codes: the keysym says it */
    if (c >= 0xF700 && c <= 0xF8FF) return 0;            /* AppKit's function-key range */
    if (c >= 0xD800 && c <= 0xDFFF) return 0;            /* half a surrogate pair */
    return (uint32_t)c;
}

static NSColor *colorFromRgb(uint32_t rgb)
{
    return [NSColor colorWithSRGBRed:((rgb >> 16) & 0xff) / 255.0
                               green:((rgb >> 8) & 0xff) / 255.0
                                blue:(rgb & 0xff) / 255.0
                               alpha:1.0];
}

NSColor *OsiAccentColor(void)
{
    return colorFromRgb(OSISESSION_ACCENT_RGB);
}

NSColor *OsiAccentTextColor(void)
{
    static NSColor *color;
    if (!color) {
        /* Resolved per appearance at draw time, so it follows a switch
         * between light and dark while the app runs. */
        color = [NSColor colorWithName:@"OsiAccentText" dynamicProvider:^NSColor *(NSAppearance *a) {
            NSAppearanceName best = [a bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua,
                                                                           NSAppearanceNameDarkAqua]];
            return colorFromRgb([best isEqualToString:NSAppearanceNameDarkAqua]
                                    ? OSISESSION_ACCENT_RGB : OSISESSION_ACCENT_DARK_RGB);
        }];
    }
    return color;
}
