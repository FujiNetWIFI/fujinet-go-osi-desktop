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

osidebug *osidebug_get(osisession *sess)
{
    if (!sess)
        return NULL;
    if (!sess->debugger)
        sess->debugger = osidebug_create();
    return sess->debugger;
}

/* The FujiNet trace is always on: it is cheap, and it is most useful about
 * what happened before anyone thought to look. */
void osidebug_trace_fujinet(struct osisession *sess)
{
    osidebug_fujinet_install(osidebug_get(sess));
}

void osidebug_before_power_cycle(struct osisession *sess)
{
    if (sess->debugger)
        osidebug_power_down(sess->debugger);
}

void osidebug_after_power_cycle(struct osisession *sess)
{
    if (!sess->debugger)
        return;
    osidebug_power_up(sess->debugger);
}

void osidebug_destroy(struct osisession *sess)
{
    osidebug_free(sess->debugger);
    sess->debugger = NULL;
}
