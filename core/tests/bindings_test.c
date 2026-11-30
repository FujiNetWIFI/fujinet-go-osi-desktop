/*
 * bindings_test -- the remappable table (core/src/bindings.c) with a real
 * settings store: the positional defaults on a US keyboard, joystick 1 on the
 * arrows, BREAK on Pause, the gamepads' defaults on both joysticks, stealing
 * on rebind, persistence across sessions, Defaults, and the names.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osisession.h"
#include "test_tmpdir.h"

static int failures;
static void check(int ok, const char *what)
{
    if (!ok)
    {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

int main(void)
{
    char dir[512], data[600];
    test_tmpdir(dir, sizeof dir, "bindings");
    snprintf(data, sizeof data, "%s/data", dir);
    osisession_paths paths = {dir, data, "", NULL};
    osisession *s = osisession_new(&paths);
    check(s != NULL, "a session");

    check(osisession_target_for_key(s, 'a') == OSI_TARGET_KEY(1, 6), "a is A");
    check(osisession_target_for_key(s, 'A') == OSI_TARGET_KEY(1, 6), "A (shifted) is A too");
    check(osisession_target_for_key(s, OSI_KEYSYM_BACKSPACE) == OSI_TARGET_RUB_OUT,
          "Backspace is RUB OUT");
    check(osisession_target_for_key(s, OSI_KEYSYM_ESCAPE) == OSI_TARGET_ESC, "Escape is ESC");
    check(osisession_target_for_key(s, '[') == OSI_TARGET_LINE_FEED, "[ is LINE FEED");
    check(osisession_target_for_key(s, OSI_KEYSYM_CAPS_LOCK) == OSI_TARGET_SHIFT_LOCK,
          "Caps Lock is SHIFT LOCK");
    check(osisession_target_for_key(s, '-') == OSI_TARGET_KEY(6, 4), "- is the C1P's : key");
    check(osisession_target_for_key(s, OSI_KEYSYM_PAUSE) == OSI_TARGET_BREAK, "Pause is BREAK");
    check(osisession_target_for_key(s, OSI_KEYSYM_UP) == OSI_TARGET_JOY(0, OSI_JOY_UP),
          "Up is joystick 1 up");
    check(osisession_target_for_key(s, OSI_KEYSYM_RALT) == OSI_TARGET_JOY(0, OSI_JOY_FIRE),
          "Right Alt fires joystick 1");
    check(osisession_target_for_key(s, OSI_KEYSYM_F9) == -1, "F9 is the frontend's");
    check(osisession_target_for_button(s, 0, OSI_PAD_BTN_SOUTH) == OSI_TARGET_JOY(0, OSI_JOY_FIRE),
          "South fires joystick 1 on pad 1");
    check(osisession_target_for_button(s, 1, OSI_PAD_BTN_DPAD_LEFT) == OSI_TARGET_JOY(1, OSI_JOY_LEFT),
          "the D-pad moves joystick 2 on pad 2");

    char stolen[256];
    osisession_binding_set_key(s, OSI_TARGET_BREAK, OSI_KEYSYM_F3, stolen, sizeof stolen);
    check(osisession_target_for_key(s, OSI_KEYSYM_F3) == OSI_TARGET_BREAK, "F3 is BREAK now");
    check(osisession_target_for_key(s, OSI_KEYSYM_PAUSE) == -1, "and Pause nothing");
    osisession_binding_set_key(s, OSI_TARGET_KEY(1, 7), 'a', stolen, sizeof stolen);
    check(osisession_target_for_key(s, 'a') == OSI_TARGET_KEY(1, 7), "a is Q after a rebind");
    check(strstr(stolen, "Key: A") != NULL, "the rebind names what it took");
    osisession_settings_flush(s);
    osisession_free(s);

    s = osisession_new(&paths);
    check(osisession_target_for_key(s, OSI_KEYSYM_F3) == OSI_TARGET_BREAK, "F3 is still BREAK");
    check(osisession_target_for_key(s, 'a') == OSI_TARGET_KEY(1, 7), "a is still Q");
    osisession_bindings_reset(s);
    check(osisession_target_for_key(s, 'a') == OSI_TARGET_KEY(1, 6), "Defaults: a is A again");
    check(osisession_target_for_key(s, OSI_KEYSYM_PAUSE) == OSI_TARGET_BREAK, "and Pause BREAK");

    check(!strcmp(osi_target_name(OSI_TARGET_RUB_OUT), "Key: RUB OUT"), "the names");
    check(!strcmp(osi_target_name(OSI_TARGET_JOY(1, OSI_JOY_FIRE)), "Joystick 2: Fire"),
          "joystick names");
    check(!strcmp(osi_target_name(OSI_TARGET_BREAK), "BREAK"), "BREAK's name");
    check(!osi_target_valid(OSI_TARGET_KEY(1, 0)), "row 1 column 0 is no key");
    check(!strcmp(osi_key_shifted(7, 7), "!"), "1's shifted legend is !");

    osisession_free(s);
    printf("bindings_test: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
