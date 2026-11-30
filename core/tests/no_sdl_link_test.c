/*
 * no_sdl_link_test -- the core links and runs on its own: no SDL, no
 * session, no frontend. Links osi_core alone (a session symbol would fail
 * the link), runs the staged wire codec's self test, and runs the host for a
 * few frames with the card on J1 and no FujiNet to talk to (the link stays
 * down; the ROM's prompt still comes up).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "host.h"
#include "fujibus.h"

static int failures;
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

int main(void)
{
    osi_host_opts_t ho;
    char text[4096];
    int waited = 0;

    check(fujibus_selftest(), "the staged fujibus codec passes its self test");

    memset(&ho, 0, sizeof ho);
    ho.m.machine = OSI_MACHINE_C1P_SERIES2;
    ho.m.ram_kb = 8;
    ho.m.has630 = true;
    ho.m.area = OSI_AREA_TV;
    ho.m.shift_lock = true;
    ho.card = true;
    ho.card_saved = 0x0F;                /* C1P_SET_ALL */
    ho.boip_hostport = "127.0.0.1:1";    /* nobody there: the link stays down */
    check(osi_host_start(&ho) == 0, "the host starts the C1P with the card");
    while (waited < 10000 && osi_host_frame_count() < 30)
    {
        sleep_ms(10);
        waited += 10;
    }
    check(osi_host_frame_count() >= 30, "the C1P runs frames");
    osi_host_screen_text(text, sizeof text);
    check(strstr(text, "D/C/W/M ?") != NULL, "the ROM asks D/C/W/M?");
    int w, h;
    osi_host_frame_size(&w, &h);
    check(w == 384 && h == 192, "the TV's area is 384 x 192");
    osi_host_card_info_t ci;
    osi_host_card_info(&ci);
    check(ci.present && !ci.link_up, "the card is there, its link down");
    check(ci.enabled == 0x0F, "the card's RAM and floppy are on");
    osi_host_stop();
    check(!osi_host_is_running(), "and stops");

    printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
