/*
 * controls_test -- the Controllers window's layout (core/src/controls.c), no
 * machine: every key of the matrix that exists is on the keyboard exactly once
 * (52 of them, and BREAK makes the photo's 53), both joysticks' four arrows and fire; nothing pressable
 * overlaps; the hit test finds each part from its middle; the stick's gesture
 * maps the eight directions.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>

#include "osisession.h"

static int failures;
static void check(int ok, const char *what)
{
    if (!ok)
    {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

static int pressable(int kind)
{
    return kind == OSI_CTL_KEY || kind == OSI_CTL_LATCH || kind == OSI_CTL_BREAK ||
           kind == OSI_CTL_JOY_DIR || kind == OSI_CTL_JOY_FIRE;
}

int main(void)
{
    int n;
    float w, h;
    char what[160];
    const osi_control *c = osisession_controls_layout(OSI_MACHINE_C1P_SERIES2, &n, &w, &h);
    check(c && n > 60 && w > 10 && h > 8, "a layout");

    int seen[OSI_TARGET_COUNT] = {0};
    int keys = 0;
    for (int i = 0; i < n; i++)
    {
        if (!pressable(c[i].kind))
            continue;
        check(osi_target_valid(c[i].target), "every pressable part drives a valid target");
        if (c[i].target >= 0 && c[i].target < OSI_TARGET_COUNT)
            seen[c[i].target]++;
        if (c[i].kind == OSI_CTL_KEY || c[i].kind == OSI_CTL_LATCH)
            keys++;
        check(c[i].x >= 0 && c[i].y >= 0 && c[i].x + c[i].w <= w && c[i].y + c[i].h <= h,
              "inside the window");
        snprintf(what, sizeof what, "part %d (%s) is hit from its middle", i, c[i].label);
        int hit = osisession_controls_hit(0, c[i].x + c[i].w / 2, c[i].y + c[i].h / 2);
        check(hit == i, what);
        for (int j = 0; j < i; j++)
        {
            if (!pressable(c[j].kind))
                continue;
            int over = c[i].x < c[j].x + c[j].w && c[j].x < c[i].x + c[i].w &&
                       c[i].y < c[j].y + c[j].h && c[j].y < c[i].y + c[i].h;
            snprintf(what, sizeof what, "%s and %s do not overlap", c[i].label, c[j].label);
            check(!over, what);
        }
    }
    snprintf(what, sizeof what, "52 keys of the matrix on the keyboard, and BREAK: 53 (%d)", keys);
    check(keys == 52 && seen[OSI_TARGET_BREAK] == 1, what);
    for (int t = 0; t < OSI_TARGET_SYSACT(0); t++)
    {
        if (!osi_target_valid(t))
            continue;
        snprintf(what, sizeof what, "%s is on the window once (%d)", osi_target_name(t), seen[t]);
        check(seen[t] == 1, what);
    }
    check(osisession_controls_hit(0, -5, -5) == -1, "nothing outside");

    /* the stick: dead middle, the four ways and a diagonal */
    check(osisession_stick_from_vector(0.1f, 0.1f, 1.0f) == 0, "the middle is no direction");
    check(osisession_stick_from_vector(1, 0, 1) == 1u << OSI_JOY_RIGHT, "right");
    check(osisession_stick_from_vector(-1, 0, 1) == 1u << OSI_JOY_LEFT, "left");
    check(osisession_stick_from_vector(0, -1, 1) == 1u << OSI_JOY_UP, "up (screen y goes down)");
    check(osisession_stick_from_vector(0, 1, 1) == 1u << OSI_JOY_DOWN, "down");
    check(osisession_stick_from_vector(1, -1, 1) == ((1u << OSI_JOY_RIGHT) | (1u << OSI_JOY_UP)),
          "up and right");

    printf("controls_test: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
