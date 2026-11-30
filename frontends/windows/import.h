/*
 * File choosers: disk images for the SD host, cassette files, and Open SD
 * Folder -- see import.c.
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef OSI_WIN_IMPORT_H
#define OSI_WIN_IMPORT_H

#include <windows.h>

#include "osisession.h"

/* Asks for disk images (.65d .os5 .zip, several) and copies them onto
 * FujiNet's SD host, then says so in one message box. Returns how many were
 * copied, or -1 when the chooser was cancelled. The chooser and the boxes
 * have a Help button, which sends the owner the registered message
 * osi_import_help_msg(). */
int osi_import_disks(HWND owner, osisession *session);

/* Imports dropped or named files (osisession_import_media: a disk to SD, a
 * cassette file to the tape, anything else to the SD folder). Failures get
 * one message box for the lot; what went where is written to note, for the
 * caller's toast. Returns how many went in. */
int osi_import_dropped(HWND owner, osisession *session, const char *const *paths, int n, char *note,
                       int notesz);

/* A cassette file (.bas .lod .txt) to play; 1 if one was chosen. */
int osi_pick_tape(HWND owner, char *path, DWORD pathsz);
/* Where to save the recording; 1 if a name was chosen. */
int osi_pick_tape_save(HWND owner, char *path, DWORD pathsz);

/* The message the Help button of those windows sends their owner. */
UINT osi_import_help_msg(void);

/* Opens FujiNet's SD folder in Explorer (made first if it is missing). */
void osi_open_sd_folder(HWND owner, osisession *session);

#endif
