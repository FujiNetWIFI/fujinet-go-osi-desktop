/*
 * AppKit key events to X11/xkb keysyms, by hardware key code through the
 * session's HID table -- the same physical-key route the other frontends
 * take, so a binding names the key whatever Shift or the layout is doing.
 *
 * Written to the family's AppKit pattern; built and verified on CI only (no
 * Apple toolchain here).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#import <Cocoa/Cocoa.h>
#include <stdint.h>

/* Returns the keysym, or 0 when the key has no equivalent worth forwarding. */
uint32_t OsiKeysymFromEvent(NSEvent *event);

/* The keysym for a modifier flag change (flagsChanged), or 0. Sets *down. */
uint32_t OsiKeysymFromFlagsChange(NSEvent *event, int *down);

/* The OSI_MOD_* bits for a set of modifier flags. Control is OSI_MOD_CTRL:
 * on the C1P it is the CTRL key (Ctrl+C stops BASIC), never an app shortcut;
 * Command is OSI_MOD_META and belongs to the menus. */
unsigned OsiModsFromFlags(NSEventModifierFlags flags);

/* The character a key press typed, for osisession_key_event: the event's
 * characters, or with Control held the character the key makes without it
 * (AppKit would hand over a control code); 0 for a key that types none (arrows,
 * function keys, Return/Tab/Escape/Delete, which the keysym carries). */
uint32_t OsiUnicodeFromEvent(NSEvent *event);

/* This app's accent colour (OSISESSION_ACCENT_RGB): the C1P nameplate's
 * aluminium (#75859E). For fills and highlights; dark text sits on it. */
NSColor *OsiAccentColor(void);

/* The accent for TEXT and thin strokes: on a light appearance it is
 * OSISESSION_ACCENT_DARK_RGB (#4C5767) instead. */
NSColor *OsiAccentTextColor(void);
