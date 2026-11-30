/*
 * The emulator display: a GtkWidget that pulls frames from the session on
 * the compositor's own frame clock.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <adwaita.h>

#include "osisession.h"

#define OSI_TYPE_DISPLAY (osi_display_get_type())
G_DECLARE_FINAL_TYPE(OsiDisplay, osi_display, OSI, DISPLAY, GtkWidget)

GtkWidget *osi_display_new(osisession *session);
/* The picture's shape, width : height (osisession_display_aspect: the
 * television's 4:3, or square pixels). */
void osi_display_set_aspect(OsiDisplay *self, int num, int den);
void osi_display_set_smooth(OsiDisplay *self, gboolean smooth);
