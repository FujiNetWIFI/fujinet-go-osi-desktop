/*
 * vidtab_live_test -- the Video tab against the real machine: the CONFIG
 * cartridge on the app's stand-in BIOS through a whole session (which draws
 * nothing, so the test paints the VRAM through the debugger first). Running:
 * every view draws at its size with ink on it, the tables fill. Stopped,
 * several times over: Display is exactly the frame the session publishes (a
 * stop is only reported once its state is published, and the session drops
 * identical frames, so the compare retries), Beam and Decoded work, the
 * inspector reads the engine's own cell, and the machine runs on afterwards.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "osisession.h"
#include "osidebug.h"
#include "osividtab.h"
#include "test_tmpdir.h"

static int failures;
static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok)
        failures++;
}

static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static int wait_stopped(osidebug *dbg, int want, int timeout_ms)
{
    for (int waited = 0; waited < timeout_ms; waited += 5)
    {
        if (!!osidebug_is_stopped(dbg) == want)
            return 1;
        sleep_ms(5);
    }
    return 0;
}

static uint32_t frame_copy[OSISESSION_FB_WIDTH * OSISESSION_FB_HEIGHT];

int main(void)
{
    char cfg[512], data[512];
    osisession_paths paths;
    osisession_start_opts opts;
    osisession *sess;
    osidebug *dbg;
    osivid_tab *tab;
    const uint32_t *pic;
    int wide, high;
    uint64_t start;

    setvbuf(stdout, NULL, _IOLBF, 0);
    test_tmpdir(cfg, sizeof cfg, "vcfg");
    test_tmpdir(data, sizeof data, "vdata");
    memset(&paths, 0, sizeof paths);
    paths.config_dir = cfg;
    paths.data_dir = data;
    paths.fujinet_lib = "";
    sess = osisession_new(&paths);
    if (!sess)
        return 1;
    osisession_default_opts(sess, &opts);
    opts.enable_fujinet = 0;
    opts.enable_audio = 0;
    opts.enable_gamepad = 0;
    if (osisession_start(sess, &opts) != 0)
    {
        printf("SKIP: the session does not start CONFIG here\n");
        osisession_free(sess);
        return 77;
    }
    check(1, "session starts (CONFIG)");
    dbg = osisession_debugger(sess);
    osidebug_attach(dbg);
    osidebug_resume(dbg);
    tab = osivid_tab_new(dbg);
    check(tab != NULL, "tab");
    start = osisession_frame_count(sess);
    for (int waited = 0; waited < 8000 && osisession_frame_count(sess) < start + 120; waited += 10)
        sleep_ms(10);

    /* The stand-in BIOS draws nothing, so the test paints the VRAM itself while
     * stopped: a pattern over the visible area and a palette on every row. */
    osidebug_stop(dbg);
    check(wait_stopped(dbg, 1, 3000), "stopped to paint the VRAM");
    for (int row = 0; row < OSIDEBUG_VRAM_ROWS; row++)
    {
        const int pal = row & 3;

        for (int col = OSIDEBUG_VIS_COL0; col < OSIDEBUG_VIS_COL0 + OSIDEBUG_VIS_COLS; col++)
            osidebug_write(dbg, OSI_SPACE_VRAM, (uint32_t)(row * OSIDEBUG_VRAM_COLS + col),
                           (uint8_t)((row + col / 3) & 3));
        osidebug_write(dbg, OSI_SPACE_VRAM, (uint32_t)(row * OSIDEBUG_VRAM_COLS + OSIDEBUG_PAL_COL_A),
                       (uint8_t)((pal & 1) << 1));
        osidebug_write(dbg, OSI_SPACE_VRAM, (uint32_t)(row * OSIDEBUG_VRAM_COLS + OSIDEBUG_PAL_COL_B),
                       (uint8_t)(pal & 2));
    }
    osidebug_resume(dbg);
    start = osisession_frame_count(sess);
    for (int waited = 0; waited < 8000 && osisession_frame_count(sess) < start + 30; waited += 10)
        sleep_ms(10);

    /* running: every view, at its size, with ink */
    osivid_tab_set_zoom(tab, 1);
    osivid_tab_set_overlays(tab, 0);
    for (int view = 0; view < OSIVID_V_COUNT; view++)
    {
        const int whole = view == OSIVID_V_DECODED || view == OSIVID_V_VALUES;
        int lit = 0;

        osivid_tab_set_view(tab, view);
        check((osivid_tab_refresh(tab, 1) & OSIVID_TAB_PICTURE) != 0, osivid_view_name(view));
        pic = osivid_tab_picture(tab, &wide, &high);
        check(pic && wide == (whole ? 256 : 204) && high == (whole ? 256 : 232), "...its size (running)");
        for (int pos = 0; pic && pos < wide * high; pos++)
            lit += pic[pos] != pic[0];
        check(lit > 50, "...with ink on it");
    }
    {
        const osivid_reg *regs;
        const osivid_line_row *rows;
        char text[8192];

        check(osivid_tab_regs(tab, &regs) == 6, "registers (running)");
        check(osivid_tab_lines(tab, &rows) == 64, "64 lines (running)");
        check(osivid_tab_text(tab, OSIVID_S_TIMING, text, sizeof text) > 40 && strstr(text, "Strobes"), "timing text");
    }

    /* stopped, several times over */
    for (int round = 0; round < 4; round++)
    {
        int diff = -1, tries;

        osidebug_stop(dbg);
        check(wait_stopped(dbg, 1, 3000), "stopped");
        for (tries = 0; tries < 20 && diff != 0; tries++)
        {
            uint64_t serial = 0;

            sleep_ms(30);
            osivid_tab_set_view(tab, OSIVID_V_DISPLAY);
            osivid_tab_refresh(tab, 1);
            pic = osivid_tab_picture(tab, &wide, &high);
            osisession_copy_frame(sess, frame_copy, &serial);
            diff = pic && wide == OSISESSION_FB_WIDTH && high == OSISESSION_FB_HEIGHT ? 0 : -1;
            for (int pos = 0; diff == 0 && pos < wide * high; pos++)
                diff += pic[pos] != (frame_copy[pos] | 0xff000000u);
        }
        if (diff != 0)
        {
            printf("      %d pixel(s) differ after %d tries (pic %p %dx%d)\n", diff, tries, (const void *)pic, wide, high);
            for (int pos = 0; pic && pos < wide * high; pos++)
                if (pic[pos] != (frame_copy[pos] | 0xff000000u))
                    printf("      at %d,%d: tab %08X session %08X\n", pos % wide, pos / wide, pic[pos], frame_copy[pos]);
        }
        check(diff == 0, "stopped: Display is exactly the session's frame");

        osivid_tab_set_view(tab, OSIVID_V_BEAM);
        osivid_tab_refresh(tab, 1);
        pic = osivid_tab_picture(tab, &wide, &high);
        check(pic && wide == 204 && high == 232, "Beam is available while stopped");
        check(osivid_tab_beam_permille(tab) >= 0 && osivid_tab_beam_permille(tab) <= 1000, "the beam is reported");

        osivid_tab_set_view(tab, OSIVID_V_DECODED);
        osivid_tab_refresh(tab, 1);
        pic = osivid_tab_picture(tab, &wide, &high);
        check(pic && wide == 256, "Decoded while stopped");
        {
            /* a hover on the visible area's top-left cell reads the engine's own cell */
            osidebug_vram_cell cell;
            const osivid_pixel *pix;

            osivid_tab_set_zoom(tab, 2);
            osivid_tab_refresh(tab, 1);
            osivid_tab_hover(tab, OSIDEBUG_VIS_COL0 * 4 + 1, OSIDEBUG_VIS_ROW0 * 8 + 1);
            pix = osivid_tab_pixel(tab);
            check(osidebug_vram_cell_get(dbg, OSIDEBUG_VIS_ROW0, OSIDEBUG_VIS_COL0, &cell) == 0 && pix && pix->valid &&
                      pix->value == cell.value && pix->rgb == (cell.rgb | 0xff000000u),
                  "the inspector reads the cell the engine does");
            osivid_tab_hover(tab, -1, -1);
            osivid_tab_set_zoom(tab, 1);
        }
        osidebug_resume(dbg);
        check(wait_stopped(dbg, 0, 3000), "running again");
        sleep_ms(60);
    }

    osivid_tab_free(tab);
    osisession_stop(sess);
    osisession_free(sess);
    printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
