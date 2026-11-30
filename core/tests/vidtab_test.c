/*
 * vidtab_test -- the Video tab's controller (core/include/osividtab.h) and the
 * engine's video views under it, on a stopped machine whose screen is written
 * through the engine's own spaces and by a little program: the six views' sizes
 * and pixels, the overlays, the beam view's dimming, hover and pin and the
 * marks they leave, the inspector's text, Break on writes, the five sections'
 * tables and the write log's filters, the scripted-capture variables, and the
 * tab with no machine.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "debugger_internal.h"
#include "osi_roms.h"
#include "osividtab.h"

#ifdef _WIN32
/* MinGW's C runtime has no setenv/unsetenv */
static int setenv(const char *name, const char *value, int overwrite)
{
    (void)overwrite;
    return _putenv_s(name, value);
}
static int unsetenv(const char *name)
{
    return _putenv_s(name, "");
}
#endif

static int fails;
#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                        \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
            fails++;                                                           \
        }                                                                      \
    } while (0)

static osidebug *dbg;

static void sleep_ms(int msec)
{
    struct timespec tspec = { msec / 1000, (long)(msec % 1000) * 1000000L };
    nanosleep(&tspec, NULL);
}

static int wait_stop(uint64_t before, int msec)
{
    for (int waited = 0; waited < msec; waited += 5)
    {
        if (osidebug_stop_serial(dbg) != before && osidebug_is_stopped(dbg))
            return 1;
        sleep_ms(5);
    }
    return 0;
}

static void poke(uint16_t addr, const uint8_t *bytes, int num)
{
    for (int idx = 0; idx < num; idx++)
        osidebug_write(dbg, OSI_SPACE_CPU, (uint32_t)(addr + idx), bytes[idx]);
}

/* a frame, so the pictures are of the state the test wrote */
static void one_frame(void)
{
    const uint64_t serial = osidebug_stop_serial(dbg);
    osidebug_frame(dbg, 1);
    CHECK(wait_stop(serial, 3000), "a frame");
}

static int lit_dots(int code)
{
    int num = 0;
    for (int line = 0; line < 8; line++)
        for (int bits = osi_rom_chargen[((code & 255) << 3 | line) & 0x7FF]; bits; bits >>= 1)
            num += bits & 1;
    return num;
}

static const uint32_t *pic(osivid_tab *tab, int *wid, int *hgt)
{
    osivid_tab_refresh(tab, 1);
    return osivid_tab_picture(tab, wid, hgt);
}

int main(void)
{
    osi_host_opts_t opts;
    osivid_tab *tab;
    const uint32_t *pixels;
    int wid, hgt;
    unsigned flags;
    uint64_t serial;
    static const uint8_t k_prog[] = {
        0xA9, 0x41,             /* 0300 LDA #$41 */
        0x8D, 0x85, 0xD0,       /* 0302 STA $D085 */
        0xEA,                   /* 0305 NOP */
        0x4C, 0x06, 0x03,       /* 0306 JMP $0306 */
    };

    /* the tab with no machine at all */
    dbg = osidebug_create();
    tab = osivid_tab_new(dbg);
    flags = osivid_tab_refresh(tab, 1);
    CHECK((flags & OSIVID_TAB_OFF) && osivid_tab_picture(tab, &wid, &hgt) == NULL, "no machine: off");
    CHECK(!strcmp(osivid_tab_why(tab), "The machine is not running."), "why: %s", osivid_tab_why(tab));
    CHECK(osivid_tab_break_on_cell(tab) == -1 && !osivid_tab_can_break(tab), "nothing to break on");
    {
        char text[256];
        CHECK(osivid_tab_text(tab, OSIVID_S_CELL, text, sizeof text) > 0 && strstr(text, "not running"), "text: %s", text);
    }
    osivid_tab_free(tab);
    tab = osivid_tab_new(NULL);
    CHECK((osivid_tab_refresh(tab, 1) & OSIVID_TAB_OFF) != 0, "a tab with no engine is off too");
    osivid_tab_free(tab);

    memset(&opts, 0, sizeof opts);
    opts.m.machine = OSI_MACHINE_C1P_SERIES2;
    opts.m.ram_kb = 8;
    opts.m.has630 = 1;
    opts.m.area = OSI_AREA_TV;
    opts.m.phosphor = OSI_PHOSPHOR_GREEN;
    if (osi_host_start(&opts) != 0)
    {
        printf("FAIL: start: %s\n", osi_host_last_error());
        return 1;
    }
    serial = osidebug_stop_serial(dbg);
    osidebug_attach(dbg);
    CHECK(wait_stop(serial, 3000), "attach stops");
    poke(0x0300, k_prog, sizeof k_prog);
    {
        /* park the CPU in a spin so the frames leave the screen alone */
        static const uint8_t spin[] = { 0x4C, 0x80, 0x03 };
        poke(0x0380, spin, sizeof spin);
        osidebug_cpu_set(dbg, OSI_REG_PC, 0x0380);
    }

    /* ---- tables of names ---- */
    {
        int num;
        const osivid_overlay_info *ovl = osivid_overlays(&num);
        CHECK(num == 5 && !strcmp(ovl[0].name, "visible") && ovl[0].bit == OSIVID_OV_VISIBLE && !strcmp(ovl[4].name, "dirty"),
              "overlays");
        CHECK(!strcmp(osivid_view_name(OSIVID_V_RASTER), "Raster") && !strcmp(osivid_view_key(OSIVID_V_COLORS), "colours") &&
              !strcmp(osivid_section_name(OSIVID_S_ROWS), "Rows") && !strcmp(osivid_section_key(OSIVID_S_WRITES), "writes"),
              "names");
        CHECK(osivid_section_from_name("reg") == OSIVID_S_REGISTERS && osivid_section_from_name("colors") == OSIVID_S_COLOURS &&
              osivid_section_from_name("t") == OSIVID_S_TIMING && osivid_section_from_name("zzz") == -1, "section by name");
        CHECK(osivid_zooms(&num)[0] == 0 && osivid_zooms(&num)[num - 1] == 16 && num == 9, "zooms");
    }

    /* ---- the views' sizes ---- */
    tab = osivid_tab_new(dbg);
    CHECK(osivid_tab_view(tab) == OSIVID_V_DISPLAY && osivid_tab_zoom(tab) == 0 &&
          osivid_tab_overlays(tab) == (OSIVID_OV_VISIBLE | OSIVID_OV_BEAM), "defaults");
    osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0x00);
    osidebug_write(dbg, OSI_SPACE_VRAM, 0x85, 'A');
    osidebug_write(dbg, OSI_SPACE_VRAM, 20 * 32 + 5, 'A');
    one_frame();
    flags = osivid_tab_refresh(tab, 1);
    CHECK((flags & OSIVID_TAB_PICTURE) && (flags & OSIVID_TAB_TABLES) && !(flags & OSIVID_TAB_OFF), "first refresh: %u", flags);
    pixels = osivid_tab_picture(tab, &wid, &hgt);
    CHECK(pixels && wid == 768 && hgt == 384 && osivid_tab_effective_zoom(tab) == 2, "Display fits the viewport at x2: %d x %d", wid, hgt);
    osivid_tab_set_viewport(tab, 400, 200);
    osivid_tab_refresh(tab, 0);
    pixels = osivid_tab_picture(tab, &wid, &hgt);
    CHECK(pixels && wid == 384 && hgt == 192 && osivid_tab_effective_zoom(tab) == 1, "a smaller viewport: x1");
    osivid_tab_set_zoom(tab, 3);
    pixels = pic(tab, &wid, &hgt);
    CHECK(pixels && wid == 1152 && hgt == 576, "zoom 3: %d x %d", wid, hgt);
    osivid_tab_set_zoom(tab, 1);
    {
        static const struct { int view, wid, hgt; } sizes[OSIVID_V_COUNT] = {
            { OSIVID_V_DISPLAY, 384, 192 }, { OSIVID_V_RASTER, 512, 256 }, { OSIVID_V_BEAM, 512, 256 },
            { OSIVID_V_CELLS, 512, 512 }, { OSIVID_V_COLORS, 512, 512 }, { OSIVID_V_CHARSET, 256, 256 },
        };
        for (int idx = 0; idx < OSIVID_V_COUNT; idx++)
        {
            osivid_tab_set_view(tab, sizes[idx].view);
            pixels = pic(tab, &wid, &hgt);
            CHECK(pixels && wid == sizes[idx].wid && hgt == sizes[idx].hgt && (pixels[0] >> 24) == 0xFF, "view %s: %d x %d", osivid_view_name(idx), wid, hgt);
        }
    }

    /* ---- pixels ---- */
    osivid_tab_set_view(tab, OSIVID_V_DISPLAY);
    osivid_tab_set_overlays(tab, 0);
    pixels = pic(tab, &wid, &hgt);
    {
        int lit = 0;
        for (int posy = 0; posy < 8; posy++)
            for (int posx = 0; posx < 16; posx++)
                if (pixels[posy * wid + posx] != 0xFF000000u)
                {
                    lit++;
                    CHECK(pixels[posy * wid + posx] == 0xFF33FF66u, "a lit dot is the green phosphor: %08X", pixels[posy * wid + posx]);
                }
        CHECK(lit == lit_dots('A') * 2, "cell (4, 5) shows an 'A': %d lit pixels, want %d", lit, lit_dots('A') * 2);
    }
    /* colour: 630 on, cell (4, 5) red */
    osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0x02);
    osidebug_write(dbg, OSI_SPACE_COLOR, 0x85, 2);
    one_frame();
    pixels = pic(tab, &wid, &hgt);
    {
        const uint32_t fore = osidebug_color_rgb(2, 1), back = osidebug_color_rgb(2, 0);
        int nfg = 0, nbg = 0;
        for (int posy = 0; posy < 8; posy++)
            for (int posx = 0; posx < 16; posx++)
            {
                nfg += pixels[posy * wid + posx] == fore;
                nbg += pixels[posy * wid + posx] == back;
            }
        CHECK(nfg == lit_dots('A') * 2 && nbg == 128 - nfg, "a red cell: %d fg, %d bg", nfg, nbg);
    }
    /* the raster, with and without the visible outline */
    osivid_tab_set_view(tab, OSIVID_V_RASTER);
    pixels = pic(tab, &wid, &hgt);
    CHECK(pixels[32 * wid + 80] != 0xFFFFE000u, "no outline without the overlay");
    osivid_tab_set_overlays(tab, OSIVID_OV_VISIBLE);
    pixels = pic(tab, &wid, &hgt);
    CHECK(pixels[32 * wid + 80] == 0xFFFFE000u && pixels[(32 + 191) * wid + 80 + 383] == 0xFFFFE000u && pixels[32 * wid + 79] != 0xFFFFE000u,
          "the visible area is outlined at (80, 32) 384 x 192");
    osivid_tab_set_overlays(tab, 0);
    pixels = pic(tab, &wid, &hgt);
    CHECK(pixels[(32) * wid + 80] == osidebug_color_rgb(2, 1) || pixels[(32) * wid + 80] == osidebug_color_rgb(2, 0),
          "the raster's cell (4, 5) is the same cell");
    /* grid and beam */
    {
        static uint32_t plain[512 * 256], grid[512 * 256];
        osivid_tab_set_overlays(tab, 0);
        pixels = pic(tab, &wid, &hgt);
        memcpy(plain, pixels, sizeof plain);
        osivid_tab_set_overlays(tab, OSIVID_OV_GRID);
        pixels = pic(tab, &wid, &hgt);
        memcpy(grid, pixels, sizeof grid);
        CHECK(plain[3 * wid + 16] != grid[3 * wid + 16] && plain[3 * wid + 17] == grid[3 * wid + 17] && plain[8 * wid + 5] != grid[8 * wid + 5],
              "grid lines on the cell borders (x = 16, y = 8)");
    }

    /* ---- the beam view: above the beam live, below it last frame's, dimmed ---- */
    osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0x00);
    osidebug_cpu_set(dbg, OSI_REG_PC, 0x0380);
    one_frame();
    serial = osidebug_stop_serial(dbg);
    osidebug_scanline(dbg, 100);
    CHECK(wait_stop(serial, 3000), "scanline 100");
    {
        osidebug_video vid;
        uint32_t bright, dim;
        osidebug_video_get(dbg, &vid);
        CHECK(vid.line >= 98 && vid.line < 140, "the beam is at line %d", vid.line);
        osivid_tab_set_view(tab, OSIVID_V_BEAM);
        osivid_tab_set_overlays(tab, 0);
        pixels = pic(tab, &wid, &hgt);
        /* a lit dot of the 'A' at cell row 4 (above the beam) and row 20 (below) */
        bright = dim = 0;
        for (int posy = 32; posy < 40; posy++)
            for (int posx = 0; posx < 512; posx++)
                if (pixels[posy * wid + posx] != 0xFF000000u && posx >= 80 && posx < 96 && !bright)
                    bright = pixels[posy * wid + posx];
        for (int posy = 160; posy < 168; posy++)
            for (int posx = 80; posx < 96; posx++)
                if (pixels[posy * wid + posx] != 0xFF000000u && !dim)
                    dim = pixels[posy * wid + posx];
        CHECK(bright == 0xFF33FF66u, "above the beam: bright %08X", bright);
        CHECK(dim == 0xFF197F33u, "below the beam: dimmed %08X", dim);
        osivid_tab_set_overlays(tab, OSIVID_OV_BEAM);
        pixels = pic(tab, &wid, &hgt);
        CHECK(pixels[vid.line * wid + 3] == 0xFFFF4040u, "the beam's line is drawn at %d", vid.line);
        CHECK(osivid_tab_beam_permille(tab) == vid.line * 1000 / 256, "beam permille %d", osivid_tab_beam_permille(tab));
    }

    /* ---- hover, pin, the inspector, the marks ---- */
    osivid_tab_set_view(tab, OSIVID_V_DISPLAY);
    osivid_tab_set_overlays(tab, 0);
    pixels = pic(tab, &wid, &hgt);
    CHECK(osivid_tab_pixel(tab) == NULL, "nothing inspected");
    CHECK(osivid_tab_hover(tab, 3, 3) == 1, "hover changes the readout");
    {
        const osivid_pixel *pix = osivid_tab_pixel(tab);
        int hover[4] = { 0 }, pin[4] = { 0 };
        CHECK(pix && pix->valid && pix->row == 4 && pix->col == 5 && pix->glyph == -1 && pix->cell.code == 'A' && pix->cell.addr == 0xD085 &&
              pix->cell.visible && pix->cell.color == 2 && pix->scanline == 32, "hover is cell (4, 5)");
        CHECK(strstr(pix->text, "row 4, column 5  $D085") && strstr(pix->text, "code $41  65  'A'") && strstr(pix->text, "colour 2 (red)") &&
              strstr(pix->text, "row starts at beam line 32"), "inspector text: %s", pix->text);
        CHECK(osivid_tab_hover(tab, 4, 4) == 0, "the same cell again changes nothing");
        CHECK((osivid_tab_marks(tab, hover, pin) & 3) == 1 && hover[0] == 0 && hover[1] == 0 && hover[2] == 16 && hover[3] == 8,
              "the hover mark: %d %d %d %d", hover[0], hover[1], hover[2], hover[3]);
        osivid_tab_pin(tab, 20, 12);
        pix = osivid_tab_pixel(tab);
        CHECK(pix && pix->row == 5 && pix->col == 6 && (osivid_tab_marks(tab, hover, pin) & 3) == 3 && pin[0] == 16 && pin[1] == 8,
              "pin wins over hover: (%d, %d)", pix ? pix->row : -1, pix ? pix->col : -1);
        osivid_tab_hover(tab, 100, 100);
        pix = osivid_tab_pixel(tab);
        CHECK(pix && pix->row == 5 && pix->col == 6, "a pin stays under a moving mouse");
        osivid_tab_pin(tab, 20, 12);
        CHECK(osivid_tab_pixel(tab) != NULL && osivid_tab_pixel(tab)->row == 100 / 8 + 4, "the same click unpins");
        osivid_tab_unpin(tab);
        osivid_tab_hover(tab, -5, 0);
        CHECK(osivid_tab_pixel(tab) == NULL, "off the picture: nothing");
        osivid_tab_pin_cell(tab, 4, 5);
        CHECK(osivid_tab_pixel(tab) && osivid_tab_pixel(tab)->cell.code == 'A', "pin by cell");
        osivid_tab_pin_cell(tab, 99, 5);
        CHECK(osivid_tab_pixel(tab)->row == 4, "a bad cell is ignored");
    }
    /* the zoomed picture hits the same cell */
    osivid_tab_set_zoom(tab, 3);
    pixels = pic(tab, &wid, &hgt);
    osivid_tab_unpin(tab);
    osivid_tab_hover(tab, 48, 23);
    CHECK(osivid_tab_pixel(tab) && osivid_tab_pixel(tab)->row == 4 && osivid_tab_pixel(tab)->col == 6, "x3: (48, 23) is (4, 6)");
    osivid_tab_set_zoom(tab, 1);
    pixels = pic(tab, &wid, &hgt);

    /* the charset view: a glyph, not a cell */
    osivid_tab_set_view(tab, OSIVID_V_CHARSET);
    pixels = pic(tab, &wid, &hgt);
    osivid_tab_hover(tab, 16 * 5 + 3, 16 * 4 + 3);
    {
        const osivid_pixel *pix = osivid_tab_pixel(tab);
        CHECK(pix && pix->valid && pix->glyph == 0x45 && pix->row == 4 && pix->col == 5 && strstr(pix->text, "glyph $45") && strstr(pix->text, "'E'"),
              "charset hover is glyph $45: %s", pix ? pix->text : "");
        CHECK(!osivid_tab_can_break(tab), "no break on a glyph");
    }
    {
        int hover[4];
        CHECK((osivid_tab_marks(tab, hover, NULL) & 1) && hover[0] == 80 && hover[1] == 64 && hover[2] == 16, "glyph mark");
    }
    /* the cells and colours views */
    osivid_tab_set_view(tab, OSIVID_V_CELLS);
    pixels = pic(tab, &wid, &hgt);
    osivid_tab_hover(tab, 5 * 16 + 4, 4 * 16 + 4);
    CHECK(osivid_tab_pixel(tab) && osivid_tab_pixel(tab)->row == 4 && osivid_tab_pixel(tab)->col == 5 &&
          osivid_tab_pixel(tab)->cell.code == 'A', "cells view hover");
    {
        int hover[4];
        CHECK((osivid_tab_marks(tab, hover, NULL) & 1) && hover[0] == 80 && hover[1] == 64 && hover[2] == 16 && hover[3] == 16,
              "cells mark");
    }
    osivid_tab_set_view(tab, OSIVID_V_COLORS);
    pixels = pic(tab, &wid, &hgt);
    CHECK(pixels[(4 * 16 + 1) * wid + 5 * 16 + 1] == osidebug_color_rgb(2, 0) && pixels[(4 * 16 + 8) * wid + 5 * 16 + 8] == osidebug_color_rgb(2, 1),
          "the colours view paints cell (4, 5) red on dim red");
    osivid_tab_set_view(tab, OSIVID_V_DISPLAY);
    pixels = pic(tab, &wid, &hgt);

    /* ---- Break on writes ---- */
    osivid_tab_pin_cell(tab, 4, 5);
    CHECK(osivid_tab_can_break(tab), "can break on a cell");
    {
        int bpid = osivid_tab_break_on_cell(tab);
        osidebug_breakpoint list[8];
        int num = osidebug_breakpoint_list(dbg, list, 8), screen = 0, color = 0;
        CHECK(bpid > 0, "a breakpoint id");
        for (int idx = 0; idx < num; idx++)
        {
            if (list[idx].type == OSIDEBUG_BP_WRITE && list[idx].start == 0xD085 && list[idx].end == 0xD085 && list[idx].id == bpid)
                screen = 1;
            if (list[idx].type == OSIDEBUG_BP_WRITE && list[idx].start == 0xD485 && list[idx].end == 0xD485)
                color = 1;
        }
        CHECK(num == 2 && screen && color, "a WRITE breakpoint on the screen cell and, with a 630, its colour");
        CHECK(osivid_tab_break_on_cell(tab) == bpid && osidebug_breakpoint_list(dbg, list, 8) == 2, "asking again adds nothing");
        osidebug_breakpoint_enable(dbg, bpid, 0);
        CHECK(osivid_tab_break_on_cell(tab) == bpid && osidebug_breakpoint_list(dbg, list, 8) == 2 && list[0].enabled,
              "a disabled one is enabled again");
        /* it works: run the program */
        osidebug_cpu_set(dbg, OSI_REG_PC, 0x0300);
        serial = osidebug_stop_serial(dbg);
        osidebug_resume(dbg);
        CHECK(wait_stop(serial, 3000), "the breakpoint fires");
        {
            char why[128];
            osidebug_stop_reason(dbg, why, sizeof why, NULL);
            CHECK(!strncmp(why, "wrote $D085 = $41 (was $41) at $0302", 36), "reason: %s", why);
        }
        osidebug_breakpoint_clear(dbg);
    }

    /* ---- the program's own screen write: the log, heat, rows ---- */
    osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0x00);
    osidebug_write(dbg, OSI_SPACE_VRAM, 0x85, ' ');
    osidebug_cpu_set(dbg, OSI_REG_PC, 0x0380);
    one_frame();
    osidebug_screen_writes_clear(dbg);
    osidebug_cpu_set(dbg, OSI_REG_PC, 0x0300);
    serial = osidebug_stop_serial(dbg);
    osidebug_run_to(dbg, 0x0305);
    CHECK(wait_stop(serial, 3000), "run past the STA");
    osivid_tab_set_view(tab, OSIVID_V_DISPLAY);
    osivid_tab_set_overlays(tab, 0);
    {
        static uint32_t plain[384 * 192];
        pixels = pic(tab, &wid, &hgt);
        memcpy(plain, pixels, sizeof plain);
        osivid_tab_set_overlays(tab, OSIVID_OV_HEAT);
        pixels = pic(tab, &wid, &hgt);
        CHECK(plain[1 * wid + 1] != pixels[1 * wid + 1] && plain[1 * wid + 200] == pixels[1 * wid + 200], "heat tints the cell written this frame");
        osivid_tab_set_overlays(tab, OSIVID_OV_DIRTY);
        pixels = pic(tab, &wid, &hgt);
        CHECK(plain[1 * wid + 1] != pixels[1 * wid + 1], "dirty marks the cell changed since the last frame");
        osivid_tab_set_overlays(tab, 0);
    }
    osivid_tab_unpin(tab);
    osivid_tab_refresh(tab, 1);
    CHECK(osivid_tab_pixel(tab) == NULL, "(unpinned)");
    {
        const osidebug_screen_write *wrlog;
        osivid_write_filter wfilt;
        char line[200];
        int num = osivid_tab_writes(tab, &wrlog);
        CHECK(num >= 1 && wrlog[num - 1].addr == 0xD085 && wrlog[num - 1].value == 'A' && wrlog[num - 1].old == ' ' && wrlog[num - 1].pc == 0x0302,
              "the write log: %d", num);
        osivid_write_text(&wrlog[num - 1], line, sizeof line);
        CHECK(strstr(line, "pc $0302") && strstr(line, "$D085") && strstr(line, "cell 133") && strstr(line, "$41 'A' (was $20)"),
              "write text: %s", line);
        memset(&wfilt, 0, sizeof wfilt);
        wfilt.changes_only = 1;
        wfilt.this_frame = 1;
        osivid_tab_set_write_filter(tab, &wfilt);
        osivid_tab_refresh(tab, 1);
        CHECK(osivid_tab_writes(tab, &wrlog) == 1, "changes only, this frame");
        memset(&wfilt, 0, sizeof wfilt);
        wfilt.colour_only = 1;
        osivid_tab_set_write_filter(tab, &wfilt);
        osivid_tab_refresh(tab, 1);
        CHECK(osivid_tab_writes(tab, &wrlog) == 0, "colour memory writes only: none");
        memset(&wfilt, 0, sizeof wfilt);
        wfilt.inspected_cell = 1;
        osivid_tab_set_write_filter(tab, &wfilt);
        osivid_tab_pin_cell(tab, 4, 5);
        osivid_tab_refresh(tab, 1);
        CHECK(osivid_tab_writes(tab, &wrlog) == 1, "the inspected cell's writes");
        osivid_tab_pin_cell(tab, 4, 6);
        osivid_tab_refresh(tab, 1);
        CHECK(osivid_tab_writes(tab, &wrlog) == 0, "another cell has none");
        osivid_tab_write_filter(tab, &wfilt);
        CHECK(wfilt.inspected_cell == 1, "the filter reads back");
        memset(&wfilt, 0, sizeof wfilt);
        osivid_tab_set_write_filter(tab, &wfilt);
        osivid_tab_clear_writes(tab);
        osivid_tab_refresh(tab, 1);
        CHECK(osivid_tab_writes(tab, &wrlog) == 0, "clear");
        osivid_tab_unpin(tab);
    }

    /* ---- the sections ---- */
    osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0x03);
    osivid_tab_refresh(tab, 1);
    {
        const osivid_reg *regs;
        const osivid_swatch *swatch;
        const osivid_row *rows;
        const char *const *lines;
        int num = osivid_tab_regs(tab, &regs), count = 0;
        char text[8192];

        CHECK(num == 7 && !strcmp(regs[0].name, "$D800") && regs[0].addr == 0xD800 && regs[0].raw == 0x03 &&
              !strcmp(regs[0].value, "$03") && !strcmp(regs[1].name, "MODE") && !strcmp(regs[1].value, "64 x 16") &&
              !strcmp(regs[2].name, "COLOUR") && !strcmp(regs[2].value, "on") && !strcmp(regs[3].name, "DAC") &&
              !strcmp(regs[3].value, "off") && !strcmp(regs[4].name, "$F7C0") && !strcmp(regs[5].name, "$F7E0") &&
              !strcmp(regs[6].name, "$DF00"), "registers: %d", num);
        CHECK(regs[0].age == 0 || regs[0].age <= OSIVID_REG_FADE, "age");
        num = osivid_tab_swatches(tab, &swatch);
        for (int idx = 0; idx < num; idx++)
            count += (int)swatch[idx].cells;
        CHECK(num == 16 && swatch[2].nibble == 2 && !strcmp(swatch[2].name, "red") && swatch[2].fg == (osidebug_color_rgb(2, 1) | 0xFF000000u) &&
              count == 48 * 12, "16 swatches covering the %d visible cells", count);
        num = osivid_tab_rows(tab, &rows);
        CHECK(num == 16 && rows[0].scanline == 0 && rows[3].scanline == 48 && rows[2].visible && !rows[0].visible && rows[2].addr == 0xD080,
              "16 rows in 64 x 16: %d", num);
        num = osivid_tab_timing(tab, &lines);
        CHECK(num >= 6 && strstr(lines[0], "Frame\t") && strstr(lines[1], "Beam\t"), "timing: %d lines", num);
        CHECK(strstr(osivid_tab_status(tab), "\n") != NULL && strstr(osivid_tab_status(tab), "stopped"), "status: %s", osivid_tab_status(tab));
        for (int sec = 0; sec < OSIVID_S_COUNT; sec++)
            CHECK(osivid_tab_text(tab, sec, text, sizeof text) > 10, "section %s has text", osivid_section_name(sec));
        osivid_tab_text(tab, OSIVID_S_REGISTERS, text, sizeof text);
        CHECK(strstr(text, "$D800   $03") && strstr(text, "64 x 16") && strstr(text, "last write:"), "register text: %s", text);
        osivid_tab_text(tab, OSIVID_S_COLOURS, text, sizeof text);
        CHECK(strstr(text, "red") && strstr(text, "inverse red"), "colour text");
        osivid_tab_text(tab, OSIVID_S_ROWS, text, sizeof text);
        CHECK(strstr(text, "row  2") && strstr(text, "hidden"), "rows text");
        osivid_tab_text(tab, OSIVID_S_WRITES, text, sizeof text);
        osivid_tab_text(tab, OSIVID_S_TIMING, text, sizeof text);
        CHECK(strstr(text, "Beam"), "timing text");
    }
    osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0x00);

    /* ---- the scripted-capture variables ---- */
    osivid_tab_free(tab);
    setenv("OSI_DEBUGGER_VIDEO_VIEW", "ras", 1);
    setenv("OSI_DEBUGGER_VIDEO_OVERLAYS", "grid, heat", 1);
    setenv("OSI_DEBUGGER_VIDEO_ZOOM", "3", 1);
    setenv("OSI_DEBUGGER_VIDEO_SECTION", "rows", 1);
    tab = osivid_tab_new(dbg);
    CHECK(osivid_tab_view(tab) == OSIVID_V_RASTER && osivid_tab_overlays(tab) == (OSIVID_OV_GRID | OSIVID_OV_HEAT) &&
          osivid_tab_zoom(tab) == 3 && osivid_tab_env_section(tab) == OSIVID_S_ROWS, "env: view, overlays, zoom, section");
    osivid_tab_free(tab);
    setenv("OSI_DEBUGGER_VIDEO_VIEW", "colo", 1);
    setenv("OSI_DEBUGGER_VIDEO_OVERLAYS", "all", 1);
    setenv("OSI_DEBUGGER_VIDEO_ZOOM", "fit", 1);
    unsetenv("OSI_DEBUGGER_VIDEO_SECTION");
    tab = osivid_tab_new(dbg);
    CHECK(osivid_tab_view(tab) == OSIVID_V_COLORS && osivid_tab_overlays(tab) == OSIVID_OV_ALL && osivid_tab_zoom(tab) == 0 &&
          osivid_tab_env_section(tab) == OSIVID_S_CELL, "env: colours, all, fit");
    osivid_tab_free(tab);
    unsetenv("OSI_DEBUGGER_VIDEO_VIEW");
    unsetenv("OSI_DEBUGGER_VIDEO_OVERLAYS");
    unsetenv("OSI_DEBUGGER_VIDEO_ZOOM");

    /* ---- every view with every overlay, a running machine, then no machine ---- */
    tab = osivid_tab_new(dbg);
    osivid_tab_set_overlays(tab, OSIVID_OV_ALL);
    osidebug_resume(dbg);
    for (int view = 0; view < OSIVID_V_COUNT; view++)
    {
        osivid_tab_set_view(tab, view);
        pixels = pic(tab, &wid, &hgt);
        CHECK(pixels != NULL && wid > 0 && hgt > 0, "view %d draws on a running machine", view);
    }
    osivid_tab_set_view(tab, OSIVID_V_BEAM);
    osidebug_detach(dbg);
    sleep_ms(50);
    CHECK((osivid_tab_refresh(tab, 1) & OSIVID_TAB_PICTURE) != 0, "a detached machine still draws");
    osi_host_stop();
    flags = osivid_tab_refresh(tab, 0);
    CHECK((flags & OSIVID_TAB_OFF) && osivid_tab_picture(tab, &wid, &hgt) == NULL, "the machine is gone: off");
    osivid_tab_free(tab);

    /* ---- a Series I with 4K, no 630 and the whole raster: no $D800, no colour ---- */
    memset(&opts, 0, sizeof opts);
    opts.m.machine = OSI_MACHINE_C1P_SERIES1;
    opts.m.ram_kb = 4;
    opts.m.area = OSI_AREA_FULL;
    if (osi_host_start(&opts) != 0)
    {
        printf("FAIL: start Series I: %s\n", osi_host_last_error());
        return 1;
    }
    serial = osidebug_stop_serial(dbg);
    osidebug_attach(dbg);
    CHECK(wait_stop(serial, 3000), "attach stops the Series I");
    {
        osidebug_video vid;
        osidebug_cell cell;
        osidebug_region map[40];
        int num;

        osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0x01);
        osidebug_video_get(dbg, &vid);
        CHECK(vid.d800 == 0 && !vid.wide && !vid.has630 && vid.cols == 32 && vid.vis_cols == 32 && vid.vis_rows == 32 && vid.area == OSI_AREA_FULL,
              "a Series I has no $D800: the whole 32 x 32 is visible");
        CHECK(osidebug_video_view(dbg, OSIDEBUG_VIEW_FRAME, 0, 1, NULL, 0, &wid, &hgt) && wid == 512 && hgt == 256, "the whole raster is the frame");
        CHECK(osidebug_cell_get(dbg, 4, 5, &cell) == 0 && cell.color == -1 && cell.visible, "no colour memory: -1");
        num = osidebug_memory_map(dbg, map, 40);
        CHECK(num > 5 && map[0].high == 0x0FFF && !strcmp(map[0].name, "RAM 4K") && map[1].low == 0x1000 &&
              !strncmp(map[1].name, "open bus", 8), "4K of RAM, then nothing");
        tab = osivid_tab_new(dbg);
        osivid_tab_set_zoom(tab, 1);
        for (int view = 0; view < OSIVID_V_COUNT; view++)
        {
            osivid_tab_set_view(tab, view);
            CHECK(pic(tab, &wid, &hgt) != NULL, "view %d draws on a Series I", view);
        }
        osivid_tab_free(tab);
    }
    osidebug_detach(dbg);
    osi_host_stop();
    osidebug_free(dbg);

    printf(fails ? "vidtab_test: %d failed\n" : "vidtab_test: ok\n", fails);
    return fails != 0;
}
