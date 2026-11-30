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
/* A dropped or command-line file: a BIOS dump is imported, a cartridge is
 * copied to the cartridge folder and run, anything else goes to FujiNet's SD
 * folder. */
void osi_window_load_media(OsiWindow *self, const char *path);
/* A system action (OSI_SYSACT_*) from any window's keys, with the main
 * window's feedback: Reset to CONFIG toasts, Debugger Stop opens the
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

/* Import BIOS: a chooser for files (several, zips allowed) or one folder,
 * then one result dialog over `over` (the window when NULL). `apply`
 * power-cycles the console when the import supplied a BIOS that was missing
 * (or, with `retry`, a cartridge the BIOS rule refused, opens it again).
 * `done` gets the number of items imported, or -1 if the chooser was
 * cancelled. */
void osi_window_import_bios(OsiWindow *self, GtkWidget *over, gboolean folder,
                            gboolean apply, const char *retry,
                            void (*done)(int imported, gpointer user_data),
                            gpointer user_data);
/* The Help context the main window shows now: "main", "nobios" while the
 * Needs BIOS message is up, or "prefs/<page>" in Preferences. */
const char *osi_window_help_context(OsiWindow *self);

/* The accent colour (OSISESSION_ACCENT_RGB, the Videocart yellow) as CSS
 * classes every window can use: ".osi-accent" paints a widget's background in
 * it (with dark text), ".osi-accent-text" its label (a tint of it on a dark
 * theme, the darker bronze on a light one), and ".osi-pill" makes a label a
 * small rounded indicator. Installed once by the main window. */
void osi_install_accent_css(void);
