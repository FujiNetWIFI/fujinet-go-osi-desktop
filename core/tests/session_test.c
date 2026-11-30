/*
 * session_test -- the frontend contract against a real temporary XDG tree, no
 * FujiNet: the C1P powers on to the ROM's prompt (no automatic D without a
 * FujiNet), typed keys reach BASIC, SHIFT LOCK latches, positional keys and
 * the pointer hold their key in the matrix, the display area sets the frame
 * size at the next power cycle, CONFIG's CONTROL writes reach the settings as
 * the card's NVRAM, and a BASIC listing loads from the cassette and runs.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "osisession.h"
#include "test_tmpdir.h"

static int failures;
static osisession *s;

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

static void sleep_ms(int ms)
{
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static int wait_text(const char *text, int ms)
{
    char buf[8192];
    for (int t = 0; t < ms; t += 50)
    {
        osisession_screen_text(s, buf, sizeof buf);
        if (strstr(buf, text))
            return 1;
        sleep_ms(50);
    }
    osisession_screen_text(s, buf, sizeof buf);
    printf("---- no \"%s\" on the screen:\n%s----\n", text, buf);
    return 0;
}

static void type(const char *text)
{
    osisession_paste(s, text);
    for (int t = 0; t < 30000 && osisession_paste_pending(s) > 0; t += 20)
        sleep_ms(20);
}

int main(void)
{
    char dir[512], data[600], tape[700];
    test_tmpdir(dir, sizeof dir, "session");
    snprintf(data, sizeof data, "%s/data", dir);
    osisession_paths paths = {dir, data, "", NULL};
    s = osisession_new(&paths);
    check(s != NULL, "a session");

    osisession_start_opts o;
    osisession_default_opts(s, &o);
    check(o.machine == OSI_MACHINE_C1P_SERIES2 && o.ram_kb == 8 && o.has630 && o.card &&
              o.boot_fujinet && o.area == OSI_AREA_TV,
          "the defaults: Series II, 8K, a 630, the card, boot FujiNet, the TV's area");
    o.enable_audio = 0;
    o.enable_gamepad = 0;
    check(osisession_start(s, &o) == 0, "starts");
    int w, h;
    osisession_frame_size(s, &w, &h);
    check(w == 384 && h == 192, "a 384 x 192 frame");
    check(wait_text("D/C/W/M ?", 3000), "the ROM asks, and nothing answers D without a FujiNet");
    check(osisession_shift_lock(s), "SHIFT LOCK starts down");
    check(osisession_card_link_up(s) == 0, "the card is there, its link down");

    /* BASIC, typed */
    type("C");
    check(wait_text("MEMORY SIZE?", 3000), "C asks MEMORY SIZE?");
    type("\r\r");
    check(wait_text("31999 BYTES FREE", 5000), "8K + the card's 24K: 31999 bytes free");
    type("print 6*7\r");
    check(wait_text(" 42", 5000), "a lower-case command runs with SHIFT LOCK down");

    /* SHIFT LOCK latches from a press */
    osisession_press(s, OSI_TARGET_SHIFT_LOCK, 1);
    sleep_ms(100);
    osisession_press(s, OSI_TARGET_SHIFT_LOCK, 0);
    sleep_ms(100);
    check(!osisession_shift_lock(s), "a press lets SHIFT LOCK up");
    osisession_press(s, OSI_TARGET_SHIFT_LOCK, 1);
    sleep_ms(100);
    osisession_press(s, OSI_TARGET_SHIFT_LOCK, 0);
    sleep_ms(100);
    check(osisession_shift_lock(s), "and the next puts it down");

    /* positional keys and the pointer hold a key in the matrix */
    osisession_set_key_mode(s, OSI_KEYMODE_POSITIONAL);
    check(osisession_key_event(s, 'q', 'q', 1, 0, 0) == 1, "positional: q is taken");
    sleep_ms(100);
    check(osisession_target_held(s, OSI_TARGET_KEY(1, 7)), "and holds Q");
    osisession_key_event(s, 'q', 'q', 0, 0, 0);
    sleep_ms(100);
    check(!osisession_target_held(s, OSI_TARGET_KEY(1, 7)), "until it is let go");
    /* Joystick 1's fire shares row 7 column 0, a matrix position with no key:
     * the monitor's keyboard routine, which BASIC is waiting in, loops for
     * ever on it (as the ROM would on the hardware). Paused, the CPU never
     * sees it. */
    osisession_set_paused(s, 1);
    sleep_ms(100);
    osisession_pointer_press(s, OSI_TARGET_JOY(0, OSI_JOY_FIRE), 1);
    osisession_key_event(s, OSI_KEYSYM_RALT, 0, 1, 0, 0);
    osisession_key_event(s, OSI_KEYSYM_RALT, 0, 0, 0, 0);
    sleep_ms(100);
    check(osisession_target_held(s, OSI_TARGET_JOY(0, OSI_JOY_FIRE)),
          "the pointer's fire survives the keyboard letting go of it");
    osisession_pointer_press(s, OSI_TARGET_JOY(0, OSI_JOY_FIRE), 0);
    osisession_set_paused(s, 0);
    osisession_set_key_mode(s, OSI_KEYMODE_TYPING);
    check(osisession_get_int(s, "key_mode", -1) == OSI_KEYMODE_TYPING, "the key mode is a setting");
    check(osisession_key_event(s, OSI_KEYSYM_F9, 0, 1, 0, 0) == 0, "F9 is left to the frontend");

    /* CONFIG's preferences through CONTROL ($C201): $68 | 3 */
    type("\r");                          /* the Q the positional test left on the line */
    type("POKE 49665,107\r");
    sleep_ms(500);
    wait_text("POKE 49665,107", 2000);
    {
        static uint32_t px[OSISESSION_FB_MAX_WIDTH * OSISESSION_FB_MAX_HEIGHT];
        uint64_t serial = 0;
        osisession_copy_frame(s, px, &serial);
    }
    check(osisession_get_int(s, "card_prefs", -1) == 3, "the card's prefs reach the settings");

    /* the cassette: a listing LOADs and RUNs */
    snprintf(tape, sizeof tape, "%s/prog.bas", dir);
    FILE *f = fopen(tape, "w");
    fputs("10 PRINT \"TAPE\";6*9\n", f);
    fclose(f);
    type("NEW\r");
    type("LOAD\r");
    sleep_ms(300);
    check(osisession_tape_play(s, tape) == 0, "the tape plays");
    for (int t = 0; t < 10000; t += 100)
    {
        osi_tape_state ts;
        osisession_tape_state(s, &ts);
        if (!ts.playing)
            break;
        sleep_ms(100);
    }
    sleep_ms(300);
    type(" \r");
    type("RUN\r");
    check(wait_text("TAPE 54", 5000), "the loaded program runs");

    /* BREAK, then a power cycle into the whole screen memory */
    osisession_break(s);
    check(wait_text("D/C/W/M ?", 3000), "BREAK brings the prompt back");
    osisession_set_int(s, "display_area", OSI_AREA_FULL);
    check(osisession_restart(s) == 0, "a power cycle");
    osisession_frame_size(s, &w, &h);
    check(w == 512 && h == 256, "the whole screen memory: 512 x 256");

    osisession_stop(s);
    check(!osisession_is_running(s), "stops");
    osisession_free(s);
    printf("session_test: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
