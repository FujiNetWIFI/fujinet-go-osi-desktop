/*
 * The Preferences window -- see prefs.c.
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef OSI_WIN_PREFS_H
#define OSI_WIN_PREFS_H

#include "win_common.h"
#include "osisession.h"

/* What the window tells the main window. */
typedef struct {
    /* the picture options changed (applied at once) */
    void (*display_changed)(void);
    /* a BIOS import from the window succeeded: the main window follows it */
    void (*roms_changed)(void);
    /* the window closed; dirty = a setting that needs a power cycle changed */
    void (*closed)(int dirty);
} osi_prefs_hooks;

/* Shows the window, or raises it when it is open. */
void osi_prefs_show(HWND parent, osisession *session, const osi_prefs_hooks *hooks);
/* Closing without applying anything (quitting): the settings are saved. */
void osi_prefs_abandon(void);
/* An import made elsewhere: refresh what the window shows about the ROMs. */
void osi_prefs_roms_changed(void);
/* The gamepad set changed. */
void osi_prefs_gamepads_changed(void);
/* Tab and the arrow keys move between its controls; 1 if the message was used. */
int osi_prefs_pretranslate(MSG *msg);

#endif
