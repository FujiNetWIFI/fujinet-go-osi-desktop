/*
 * The main application window.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <adwaita.h>

#include "osisession.h"

#define OSI_TYPE_WINDOW (osi_window_get_type())
G_DECLARE_FINAL_TYPE(OsiWindow, osi_window, OSI, WINDOW,
                     AdwApplicationWindow)

GtkWidget *osi_window_new(AdwApplication *app, osisession *session);
/* main.c: the icon name to use (the installed id, or the in-tree art). */
const char *osi_icon_name(void);
void osi_window_toast(OsiWindow *self, const char *text);
/* A message the user has to read (a toast would vanish before the reason
 * was read): an alert with an OK button. */
void osi_window_message(OsiWindow *self, const char *heading, const char *body);
/* The display's shape: 0 = the television's 4:3, 1 = square pixels. Also
 * follows the machine (the PAL pair's square pixels are a different shape). */
void osi_window_apply_aspect(OsiWindow *self, int aspect);
/* Smooth (bilinear) scaling of the picture, or the sharp pixels. */
void osi_window_apply_smooth(OsiWindow *self, gboolean smooth);
/* A dropped or command-line file: a disk image goes to FujiNet's SD folder,
 * a tape file plays on the cassette. */
void osi_window_load_media(OsiWindow *self, const char *path);
/* A system action (OSI_SYSACT_*) from any window's keys, with the main
 * window's feedback: Power Cycle restarts the machine, Debugger Stop opens the
 * debugger. */
void osi_window_run_sysaction(OsiWindow *self, int sysact);
/* A key from any of the app's windows, handled exactly as the main window
 * handles its own: F9/F11/F12, the system actions, then the machine's keys.
 * Returns whether it was used. keycode is the GDK hardware keycode. */
gboolean osi_window_key(OsiWindow *self, guint keyval, guint keycode,
                       GdkModifierType state, gboolean down);
/* Focus left one of the app's windows: let go of every key the machine
 * holds (and forget which system-action keys were down). */
void osi_window_release_keys(OsiWindow *self);

/* The Help context the main window shows now: "main", or "prefs/<page>" in Preferences. */
const char *osi_window_help_context(OsiWindow *self);

/* The accent colour (OSISESSION_ACCENT_RGB, the C1P's aluminium) as CSS
 * classes every window can use: ".osi-accent" paints a widget's background in
 * it (with dark text), ".osi-accent-text" its label (a tint of it on a dark
 * theme, the darker variant on a light one), and ".osi-pill" makes a label a
 * small rounded indicator. Installed once by the main window. */
void osi_install_accent_css(void);
