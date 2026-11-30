/*
 * debug.c -- the session's side of the debugger: one engine per session
 * (core/debugger/debugger.c), told when a power cycle takes the machine
 * away and brings a new one up, and fed FujiNet's traffic from the start.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "session_internal.h"
#include "debugger_internal.h"

osidebug *osidebug_get(osisession *s)
{
    if (!s)
        return NULL;
    if (!s->debugger)
        s->debugger = osidebug_create();
    return s->debugger;
}

/* The FujiNet trace is always on: it is cheap, and it is most useful about
 * what happened before anyone thought to look. */
void osidebug_trace_fujinet(struct osisession *s)
{
    osidebug_fujinet_install(osidebug_get(s));
}

void osidebug_before_power_cycle(struct osisession *s)
{
    if (s->debugger)
        osidebug_power_down(s->debugger);
}

void osidebug_after_power_cycle(struct osisession *s)
{
    if (!s->debugger)
        return;
    osidebug_set_cart_path(s->debugger, s->cart_path);
    osidebug_power_up(s->debugger);
}

void osidebug_destroy(struct osisession *s)
{
    osidebug_free(s->debugger);
    s->debugger = NULL;
}
