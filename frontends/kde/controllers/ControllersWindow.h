/*
 * The Controllers window (F9): the Challenger 1P's keyboard drawn from the
 * photo of one (black keys on the putty deck under the CHALLENGER 1P
 * nameplate) with both joysticks, the gamepads with their assignments, and Map
 * mode for rebinding any control. Hidden at start; a fixed-size floating
 * window.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QWidget>

#include "osisession.h"

/* Shows the window, or hides it when it is showing. */
void osiControllersToggle(QWidget *parent, osisession *session);
bool osiControllersVisible();
/* Preferences closed or the session restarted: redraw. */
void osiControllersRefresh();
