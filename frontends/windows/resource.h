/* Menu command, control and timer IDs, and the icon.
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#define IDI_APPICON        101

/* File menu */
#define IDM_IMPORT_DISK    1001
#define IDM_OPEN_SD        1002
#define IDM_TAPE_PLAY      1003
#define IDM_TAPE_RECORD    1004
#define IDM_TAPE_STOP      1005
#define IDM_TAPE_SAVE      1006
#define IDM_EXIT           1007
/* Edit menu */
#define IDM_COPY_TEXT      1010
#define IDM_PASTE          1011
#define IDM_PASTE_CANCEL   1012
/* Machine menu */
#define IDM_BREAK          1020
#define IDM_POWER_CYCLE    1021
#define IDM_PAUSE          1022
#define IDM_SHIFT_LOCK     1023
#define IDM_KEYS_TYPING    1024
#define IDM_KEYS_POSITION  1025
#define IDM_SETTINGS       1026
/* View menu */
#define IDM_CONTROLLERS    1030
#define IDM_DEBUGGER       1031
#define IDM_FULLSCREEN     1032
/* FujiNet and Help menus */
#define IDM_FUJINET_CONFIG 1040
#define IDM_FUJINET_LOG    1041
#define IDM_FUJINET_RESTART 1042
#define IDM_HELP           1049
#define IDM_ABOUT          1050

/* The main window's status bar */
#define IDC_STATUSBAR      2003
#define IDC_LOG_EDIT       2004
#define IDC_LOG_HELP       2005

/* Timers */
#define IDT_LOG_REFRESH    1
#define IDT_STATUS         2
#define IDT_SYSACT         3
