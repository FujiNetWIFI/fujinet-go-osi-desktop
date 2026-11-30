/*
 * boot_smoke -- the host from power-on at real speed: the ROM's prompt comes
 * up, the machine runs at its own 60 Hz on the deadline ladder (within 2%),
 * the frames are the TV area's size, and the 1.97 MHz machine paces the same.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "host.h"

static int failures;
static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec / 1e9;
}

static void sleep_ms(int ms)
{
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static void run(int fast)
{
    osi_host_opts_t o;
    char what[160], text[4096];
    memset(&o, 0, sizeof o);
    o.m.machine = OSI_MACHINE_C1P_SERIES2;
    o.m.ram_kb = 8;
    o.m.cpu_fast = fast;
    o.m.has630 = true;
    o.m.area = OSI_AREA_TV;
    o.m.shift_lock = true;
    if (osi_host_start(&o) != 0)
    {
        printf("FAIL: start: %s\n", osi_host_last_error());
        failures++;
        return;
    }
    sleep_ms(1000);
    osi_host_screen_text(text, sizeof text);
    check(strstr(text, "D/C/W/M ?") != NULL, "the ROM's prompt in the TV's window");
    int w, h;
    osi_host_frame_size(&w, &h);
    check(w == 384 && h == 192, "a 384 x 192 frame");

    const uint64_t f0 = osi_host_frame_count();
    const double t0 = now_s();
    sleep_ms(3000);
    const uint64_t f1 = osi_host_frame_count();
    const double hz = (double)(f1 - f0) / (now_s() - t0);
    snprintf(what, sizeof what, "%s MHz: %.2f frames a second (want 60, within 2%%)",
             fast ? "1.97" : "0.98", hz);
    check(hz > 58.8 && hz < 61.2, what);
    osi_host_stop();
    osi_host_pacing_t pc;
    osi_host_pacing(&pc);
    printf("pacing: %llu sleeps, %.3f ms late on average, worst %.3f ms, %llu resyncs\n",
           (unsigned long long)pc.sleeps, pc.sleeps ? pc.late_ns / 1e6 / (double)pc.sleeps : 0.0,
           pc.worst_late_ns / 1e6, (unsigned long long)pc.resyncs);
}

int main(void)
{
    run(0);
    run(1);
    printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
