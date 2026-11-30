/*
 * The debugger window's one hand-drawn widget (Win32): the 8 x 8 keyboard
 * matrix of the Card & I/O tab. A small window class that paints the state
 * dbg_window.c last gave it, double buffered; it never reads the engine on
 * its own.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <windows.h>

#include "osidebug.h"

void dbg_widgets_register(HINSTANCE inst);

/* The keyboard matrix: a row per $DF00 select bit, a column per read bit,
 * each cell the key's name (osi_key_name). Held keys (joysticks included)
 * are in the accent; the selected row (a 0 in its bit of $DF00) is outlined. */
HWND dbg_matrix_create(HWND parent, int id);
void dbg_matrix_update(HWND matrix, const osidebug_io *io, HFONT mono, int mono_w, int mono_h, int dpi);
void dbg_matrix_size(int mono_w, int mono_h, int dpi, int *w, int *h);
