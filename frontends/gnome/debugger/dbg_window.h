/*
 * Debugger window for the GNOME frontend.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <adwaita.h>

#include "osisession.h"

G_BEGIN_DECLS

/* Shows (creating on first use) the debugger window for the session.
 * Showing attaches the debugger engine, which stops the machine. */
void osi_debugger_show(GtkWindow *parent, osisession *session);
/* F12: shows it, or hides it (detaching, so the machine runs on). */
void osi_debugger_toggle(GtkWindow *parent, osisession *session);

G_END_DECLS
