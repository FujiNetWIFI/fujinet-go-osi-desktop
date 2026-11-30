/*
 * Qt key events to X11/xkb keysyms.
 *
 * The session's bindings are keyed by the PHYSICAL key -- the unshifted
 * US-layout symbol of the hardware key -- so that a modifier cannot change
 * what a key means, and so that Qt's already-shifted key() cannot change
 * which binding a key hits. The route is the hardware scan code (evdev on
 * Linux) through the session's HID table, with a Qt::Key fallback for
 * anything the table has no usage for.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QKeyEvent>
#include <cstdint>

#include "osisession.h"

/* Returns the keysym, or 0 when the key has no equivalent worth forwarding. */
uint32_t osiKeysymFromQt(const QKeyEvent *e);

/* The app's own keys: F9 (Controllers), F11 (fullscreen) and F12
 * (Debugger). They are never sent to the console and cannot be bound. The
 * menus' Ctrl shortcuts are not listed: Qt takes those before a key event
 * exists, and a bare Ctrl is the console's. */
bool osiIsAppKey(const QKeyEvent *e);

/* A host key to the session: the key by position (keysym, from the scan
 * code), the character it typed, the modifiers and the repeat flag, through
 * osisession_key_event. Returns what that returns: 1 when the machine took
 * the key, 0 when it is the frontend's. */
bool osiForwardKey(osisession *session, const QKeyEvent *e, uint32_t keysym, bool down);
