/*
 * vidtab.c -- the Video tab's controller (core/include/osividtab.h), over the
 * engine's public video API: the picture is osidebug_video_view() rebuilt when
 * something it shows changed, the tables are the machine's screen and colour
 * memory, its $D800 and 630 registers, its write log and its I/O log.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <ctype.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "osividtab.h"

#define OSI_VRAM_BASE_ADDR 0xD000
#define OSI_CRAM_BASE_ADDR 0xD400
#define MAXPIX 17000000L        /* the largest picture we will build */
#define MAX_REGS 8
#define MAX_TIMING 12
#define LOG_N 16384             /* the machine's whole screen write ring */
#define IO_N 4096
#define CELLS 1024
#define MAX_ROWS 32

static const int k_zooms[] = { 0, 1, 2, 3, 4, 6, 8, 12, 16 };

struct osivid_tab {
    osidebug *dbg;
    int view, zoom, vieww, viewh;
    unsigned ovl;
    int env_section;

    /* the machine as last read */
    int have, stopped;
    uint32_t cpu_hz;
    osidebug_video vid;
    osidebug_io iost;
    uint8_t vram[CELLS], cram[CELLS];
    uint64_t sig, table_sig;
    int dirty;

    /* the picture */
    uint32_t *pic;
    size_t pic_cap;
    int picw, pich, effzoom;
    char why[200];

    /* tables */
    osivid_reg regs[MAX_REGS];
    char prev_val[MAX_REGS][24];
    int nregs, regs_primed;
    osivid_swatch swat[16];
    osivid_row rows[MAX_ROWS];
    int nrows;
    osivid_write_filter wfilt;
    osidebug_screen_write *wlist;
    int nwrites;
    osidebug_screen_write *wlog;    /* scratch: the log for the Rows table */
    osidebug_io_event *ioev;        /* scratch: the I/O log */
    char status[400];
    char timing_buf[MAX_TIMING][112];
    const char *timing_ptr[MAX_TIMING];
    int ntiming;

    /* cells */
    int hovr, hovc, pinr, pinc;     /* -1: none */
    osivid_pixel hover, pin;
};

/* ---- tables of names ----------------------------------------------------------------- */

static const osivid_overlay_info k_overlays[] = {
    { OSIVID_OV_VISIBLE, "visible", "Visible area outline" },
    { OSIVID_OV_GRID,    "grid",    "Cell grid" },
    { OSIVID_OV_BEAM,    "beam",    "Beam line" },
    { OSIVID_OV_HEAT,    "heat",    "Written this frame" },
    { OSIVID_OV_DIRTY,   "dirty",   "Changed since last frame" },
};
#define N_OVERLAYS ((int)(sizeof k_overlays / sizeof *k_overlays))

const osivid_overlay_info *osivid_overlays(int *count)
{
    if (count)
        *count = N_OVERLAYS;
    return k_overlays;
}

static const char *const k_view_names[] = { "Display", "Raster", "Beam", "Cells", "Colours", "Charset" };
static const char *const k_view_keys[] = { "display", "raster", "beam", "cells", "colours", "charset" };
static const int k_view_kind[] = { OSIDEBUG_VIEW_FRAME, OSIDEBUG_VIEW_RASTER, OSIDEBUG_VIEW_BEAM,
                                   OSIDEBUG_VIEW_CELLS, OSIDEBUG_VIEW_COLORS, OSIDEBUG_VIEW_CHARSET };
static const char *const k_sec_names[] = { "Cell", "Registers", "Colours", "Rows", "Writes", "Timing" };
static const char *const k_sec_keys[] = { "cell", "registers", "colours", "rows", "writes", "timing" };

const char *osivid_view_name(int view) { return view >= 0 && view < OSIVID_V_COUNT ? k_view_names[view] : ""; }
const char *osivid_view_key(int view) { return view >= 0 && view < OSIVID_V_COUNT ? k_view_keys[view] : ""; }
const char *osivid_section_name(int sec) { return sec >= 0 && sec < OSIVID_S_COUNT ? k_sec_names[sec] : ""; }
const char *osivid_section_key(int sec) { return sec >= 0 && sec < OSIVID_S_COUNT ? k_sec_keys[sec] : ""; }

int osivid_section_from_name(const char *name)
{
    if (!name || !*name)
        return -1;
    if (!strncasecmp(name, "colors", strlen(name)) && strlen(name) >= 4)
        return OSIVID_S_COLOURS;
    for (int sec = 0; sec < OSIVID_S_COUNT; sec++)
        if (!strncasecmp(name, k_sec_keys[sec], strlen(name)))
            return sec;
    return -1;
}

const int *osivid_zooms(int *count)
{
    if (count)
        *count = (int)(sizeof k_zooms / sizeof *k_zooms);
    return k_zooms;
}

/* ---- small helpers ---------------------------------------------------------------------- */

static uint64_t fnv(uint64_t hash, const void *data, size_t len)
{
    const uint8_t *src = data;

    while (len--)
    {
        hash ^= *src++;
        hash *= 1099511628211ull;
    }
    return hash;
}

static void why_set(osivid_tab *tab, const char *text)
{
    snprintf(tab->why, sizeof tab->why, "%s", text);
}

static char printable(int code)
{
    return code >= 0x20 && code < 0x7F ? (char)code : '.';
}

/* ---- life --------------------------------------------------------------------------------- */

osivid_tab *osivid_tab_new(osidebug *dbg)
{
    osivid_tab *tab = calloc(1, sizeof *tab);
    const char *envv;

    if (!tab)
        return NULL;
    tab->dbg = dbg;
    tab->view = OSIVID_V_DISPLAY;
    tab->ovl = OSIVID_OV_VISIBLE | OSIVID_OV_BEAM;
    tab->zoom = 0;
    tab->vieww = 384 * 2;
    tab->viewh = 192 * 2;
    tab->hovr = tab->hovc = tab->pinr = tab->pinc = -1;
    tab->dirty = 1;

    if ((envv = getenv("OSI_DEBUGGER_VIDEO_VIEW")) && *envv)
    {
        for (int idx = 0; idx < OSIVID_V_COUNT; idx++)
            if (!strncasecmp(envv, k_view_keys[idx], strlen(envv)) ||
                (idx == OSIVID_V_COLORS && !strncasecmp(envv, "colors", strlen(envv))))
            {
                tab->view = idx;
                break;
            }
    }
    if ((envv = getenv("OSI_DEBUGGER_VIDEO_OVERLAYS")))
    {
        unsigned ovl = 0;
        const char *cur = envv;

        while (*cur)
        {
            char word[32];
            size_t len = 0;

            while (*cur == ',' || *cur == ' ')
                cur++;
            while (*cur && *cur != ',' && *cur != ' ' && len < sizeof word - 1)
                word[len++] = *cur++;
            word[len] = '\0';
            if (!len)
                continue;
            if (!strcasecmp(word, "all"))
                ovl |= OSIVID_OV_ALL;
            else if (!strcasecmp(word, "none"))
                ovl = 0;
            else
                for (int idx = 0; idx < N_OVERLAYS; idx++)
                    if (!strcasecmp(word, k_overlays[idx].name))
                        ovl |= k_overlays[idx].bit;
        }
        tab->ovl = ovl;
    }
    if ((envv = getenv("OSI_DEBUGGER_VIDEO_ZOOM")) && *envv)
    {
        if (!strcasecmp(envv, "fit"))
            tab->zoom = 0;
        else
        {
            const int want = atoi(envv);

            for (size_t idx = 1; idx < sizeof k_zooms / sizeof *k_zooms; idx++)
                if (k_zooms[idx] == want)
                    tab->zoom = want;
        }
    }
    tab->env_section = OSIVID_S_CELL;
    if ((envv = getenv("OSI_DEBUGGER_VIDEO_SECTION")) && *envv)
    {
        const int sec = osivid_section_from_name(envv);

        if (sec >= 0)
            tab->env_section = sec;
    }
    return tab;
}

void osivid_tab_free(osivid_tab *tab)
{
    if (!tab)
        return;
    free(tab->pic);
    free(tab->wlist);
    free(tab->wlog);
    free(tab->ioev);
    free(tab);
}

void osivid_tab_set_view(osivid_tab *tab, int view)
{
    if (tab && view >= 0 && view < OSIVID_V_COUNT && view != tab->view)
    {
        tab->view = view;
        tab->dirty = 1;
        /* a hovered or pinned cell means something else in another view */
        tab->hovr = tab->hovc = -1;
        memset(&tab->hover, 0, sizeof tab->hover);
        if (view == OSIVID_V_CHARSET || tab->pin.glyph >= 0)
        {
            tab->pinr = tab->pinc = -1;
            memset(&tab->pin, 0, sizeof tab->pin);
        }
    }
}
int osivid_tab_view(const osivid_tab *tab) { return tab ? tab->view : 0; }
void osivid_tab_set_overlays(osivid_tab *tab, unsigned ovl)
{
    if (tab && (ovl & OSIVID_OV_ALL) != tab->ovl)
    {
        tab->ovl = ovl & OSIVID_OV_ALL;
        tab->dirty = 1;
    }
}
unsigned osivid_tab_overlays(const osivid_tab *tab) { return tab ? tab->ovl : 0; }
void osivid_tab_set_zoom(osivid_tab *tab, int zoom)
{
    if (tab && zoom >= 0 && zoom <= 16 && zoom != tab->zoom)
    {
        tab->zoom = zoom;
        tab->dirty = 1;
    }
}
int osivid_tab_zoom(const osivid_tab *tab) { return tab ? tab->zoom : 0; }
void osivid_tab_set_viewport(osivid_tab *tab, int wide, int high)
{
    if (!tab)
        return;
    if (wide < 1)
        wide = 1;
    if (high < 1)
        high = 1;
    if (wide != tab->vieww || high != tab->viewh)
    {
        tab->vieww = wide;
        tab->viewh = high;
        if (tab->zoom == 0)
            tab->dirty = 1;
    }
}
int osivid_tab_env_section(const osivid_tab *tab) { return tab ? tab->env_section : 0; }

void osivid_tab_set_write_filter(osivid_tab *tab, const osivid_write_filter *filter)
{
    if (tab && filter)
        tab->wfilt = *filter;
}
void osivid_tab_write_filter(const osivid_tab *tab, osivid_write_filter *out)
{
    if (out)
        memset(out, 0, sizeof *out);
    if (tab && out)
        *out = tab->wfilt;
}

void osivid_tab_clear_writes(osivid_tab *tab)
{
    if (tab && tab->dbg)
        osidebug_screen_writes_clear(tab->dbg);
}

/* ---- the cell inspector ------------------------------------------------------------------ */

static int row_lines(const osivid_tab *tab)
{
    return tab->vid.rows ? OSIDEBUG_RASTER_H / tab->vid.rows : 8;
}

static void locate_glyph(osivid_tab *tab, int code, osivid_pixel *outp)
{
    int len;

    (void)tab;
    memset(outp, 0, sizeof *outp);
    outp->cell.last_pc = -1;
    outp->valid = 1;
    outp->glyph = code;
    outp->row = code >> 4;
    outp->col = code & 15;
    len = snprintf(outp->text, sizeof outp->text, "glyph $%02X  %d  '%c'  (row %d, column %d of the set)\n", code,
                   code, printable(code), outp->row, outp->col);
    (void)len;
}

static void locate(osivid_tab *tab, int row, int col, osivid_pixel *outp)
{
    osidebug_cell cell;
    char fore[8], back[8];
    int len;

    memset(outp, 0, sizeof *outp);
    outp->glyph = -1;
    outp->cell.last_pc = -1;
    if (osidebug_cell_get(tab->dbg, row, col, &cell) != 0)
        return;
    outp->valid = 1;
    outp->row = row;
    outp->col = col;
    outp->cell = cell;
    outp->scanline = row * row_lines(tab);
    snprintf(fore, sizeof fore, "%06X", cell.fg & 0xFFFFFF);
    snprintf(back, sizeof back, "%06X", cell.bg & 0xFFFFFF);

    len = snprintf(outp->text, sizeof outp->text, "row %d, column %d  $%04X  (%s)\n", row, col, cell.addr,
                   cell.visible ? "visible" : "outside the TV's area");
    len += snprintf(outp->text + len, sizeof outp->text - (size_t)len, "code $%02X  %d  '%c'\n", cell.code, cell.code,
                    printable(cell.code));
    if (cell.color >= 0)
        len += snprintf(outp->text + len, sizeof outp->text - (size_t)len, "colour %d (%s)  ", cell.color,
                        osidebug_color_name(cell.color));
    len += snprintf(outp->text + len, sizeof outp->text - (size_t)len, "drawn #%s on #%s\n", fore, back);
    len += snprintf(outp->text + len, sizeof outp->text - (size_t)len, "row starts at beam line %d\n", outp->scanline);
    if (cell.writes && cell.last_pc >= 0)
        snprintf(outp->text + len, sizeof outp->text - (size_t)len,
                 "written %u time%s since the debugger attached; last by PC $%04X on frame %u line %d (was $%02X)",
                 cell.writes, cell.writes == 1 ? "" : "s", cell.last_pc, cell.last_frame, cell.last_line,
                 cell.last_old);
    else
        snprintf(outp->text + len, sizeof outp->text - (size_t)len, "not written since the debugger attached");
}

/* the picture-space rectangle of a cell in the current view, or 0 */
static int cell_mark(const osivid_tab *tab, int row, int col, int rect[4])
{
    const int zoom = tab->effzoom ? tab->effzoom : 1;
    const osidebug_video *vid = &tab->vid;
    int cellw, cellh, orgx = 0, orgy = 0;

    if (row < 0 || col < 0 || !vid->cols)
        return 0;
    switch (tab->view)
    {
    case OSIVID_V_CELLS:
    case OSIVID_V_COLORS:
        cellw = OSIDEBUG_RASTER_W / vid->cols;
        cellh = 16;
        break;
    case OSIVID_V_CHARSET:
        cellw = cellh = 16;
        break;
    default:
        cellw = OSIDEBUG_RASTER_W / vid->cols;
        cellh = OSIDEBUG_RASTER_H / vid->rows;
        if (tab->view == OSIVID_V_DISPLAY)
        {
            orgx = vid->vis_col0 * cellw;
            orgy = vid->vis_row0 * cellh;
            if (col < vid->vis_col0 || col >= vid->vis_col0 + vid->vis_cols || row < vid->vis_row0 ||
                row >= vid->vis_row0 + vid->vis_rows)
                return 0;
        }
        break;
    }
    rect[0] = (col * cellw - orgx) * zoom;
    rect[1] = (row * cellh - orgy) * zoom;
    rect[2] = cellw * zoom;
    rect[3] = cellh * zoom;
    return 1;
}

static int hit_cell(const osivid_tab *tab, int posx, int posy, int *row, int *col)
{
    const int zoom = tab->effzoom ? tab->effzoom : 1;

    if (posx < 0 || posy < 0 || !tab->picw || !tab->dbg)
        return 0;
    if (posx >= tab->picw || posy >= tab->pich)
        return 0;
    return osidebug_video_hit(tab->dbg, k_view_kind[tab->view], posx, posy, zoom, row, col) >= 0;
}

static void locate_any(osivid_tab *tab, int row, int col, osivid_pixel *outp)
{
    if (tab->view == OSIVID_V_CHARSET)
        locate_glyph(tab, row * 16 + col, outp);
    else
        locate(tab, row, col, outp);
}

int osivid_tab_hover(osivid_tab *tab, int posx, int posy)
{
    char before[sizeof tab->hover.text];
    int row, col;

    if (!tab)
        return 0;
    snprintf(before, sizeof before, "%s", tab->hover.valid ? tab->hover.text : "");
    if (hit_cell(tab, posx, posy, &row, &col))
    {
        tab->hovr = row;
        tab->hovc = col;
        locate_any(tab, row, col, &tab->hover);
    }
    else
    {
        tab->hovr = tab->hovc = -1;
        memset(&tab->hover, 0, sizeof tab->hover);
    }
    return strcmp(before, tab->hover.valid ? tab->hover.text : "") != 0;
}

void osivid_tab_pin_cell(osivid_tab *tab, int row, int col)
{
    if (!tab || !tab->dbg)
        return;
    if (row < 0 || col < 0)
        return;
    if (tab->view != OSIVID_V_CHARSET && (row >= tab->vid.rows || col >= tab->vid.cols) && tab->vid.cols)
        return;
    tab->pinr = row;
    tab->pinc = col;
    locate_any(tab, row, col, &tab->pin);
    if (!tab->pin.valid)
        osivid_tab_unpin(tab);
}

void osivid_tab_pin(osivid_tab *tab, int posx, int posy)
{
    int row, col;

    if (!tab)
        return;
    if (!hit_cell(tab, posx, posy, &row, &col))
    {
        osivid_tab_unpin(tab);
        return;
    }
    if (tab->pinr == row && tab->pinc == col)
    {
        osivid_tab_unpin(tab);
        return;
    }
    osivid_tab_pin_cell(tab, row, col);
}

void osivid_tab_unpin(osivid_tab *tab)
{
    if (!tab)
        return;
    tab->pinr = tab->pinc = -1;
    memset(&tab->pin, 0, sizeof tab->pin);
}

const osivid_pixel *osivid_tab_pixel(const osivid_tab *tab)
{
    if (!tab)
        return NULL;
    if (tab->pin.valid)
        return &tab->pin;
    if (tab->hover.valid)
        return &tab->hover;
    return NULL;
}

int osivid_tab_marks(const osivid_tab *tab, int hover[4], int pin[4])
{
    int ret = 0;

    if (!tab)
        return 0;
    if (tab->hover.valid && cell_mark(tab, tab->hovr, tab->hovc, hover))
        ret |= 1;
    if (tab->pin.valid && cell_mark(tab, tab->pinr, tab->pinc, pin))
        ret |= 2;
    return ret;
}

int osivid_tab_can_break(const osivid_tab *tab)
{
    const osivid_pixel *pixp = osivid_tab_pixel(tab);

    return tab && tab->dbg && pixp && pixp->valid && pixp->glyph < 0;
}

/* a write breakpoint on one address: the id of an existing one (enabled) or a new one */
static int break_write_at(osidebug *dbg, uint16_t addr)
{
    osidebug_breakpoint list[256];
    const int count = osidebug_breakpoint_list(dbg, list, 256);

    for (int idx = 0; idx < count; idx++)
        if (list[idx].type == OSIDEBUG_BP_WRITE && list[idx].start == addr && list[idx].end == addr &&
            !list[idx].condition[0])
        {
            if (!list[idx].enabled)
                osidebug_breakpoint_enable(dbg, list[idx].id, 1);
            return list[idx].id;
        }
    return osidebug_breakpoint_add(dbg, OSIDEBUG_BP_WRITE, addr, addr, "");
}

int osivid_tab_break_on_cell(osivid_tab *tab)
{
    const osivid_pixel *pixp = osivid_tab_pixel(tab);
    int bpid;

    if (!osivid_tab_can_break(tab))
        return -1;
    bpid = break_write_at(tab->dbg, pixp->cell.addr);
    if (bpid > 0 && tab->vid.has630)
        break_write_at(tab->dbg, (uint16_t)(pixp->cell.addr - OSI_VRAM_BASE_ADDR + OSI_CRAM_BASE_ADDR));
    return bpid > 0 ? bpid : -1;
}

/* ---- reading the machine ------------------------------------------------------------------ */

static int alloc_scratch(osivid_tab *tab)
{
    if (!tab->wlist)
        tab->wlist = calloc(OSIVID_WRITES_MAX, sizeof *tab->wlist);
    if (!tab->wlog)
        tab->wlog = calloc(LOG_N, sizeof *tab->wlog);
    if (!tab->ioev)
        tab->ioev = calloc(IO_N, sizeof *tab->ioev);
    return tab->wlist && tab->wlog && tab->ioev;
}

static void reg_set(osivid_tab *tab, int *num, const char *name, int addr, uint8_t raw, const char *value,
                    const char *meaning)
{
    osivid_reg *regp;

    if (*num >= MAX_REGS)
        return;
    regp = &tab->regs[*num];
    memset(regp, 0, sizeof *regp);
    regp->name = name;
    regp->addr = addr;
    regp->raw = raw;
    snprintf(regp->value, sizeof regp->value, "%s", value);
    snprintf(regp->meaning, sizeof regp->meaning, "%s", meaning);
    snprintf(regp->last, sizeof regp->last, "%s", "never");
    (*num)++;
}

static void build_regs(osivid_tab *tab)
{
    const osidebug_video *vid = &tab->vid;
    const osidebug_io *iost = &tab->iost;
    int ages[MAX_REGS], num = 0, got;
    char value[24], meaning[128];

    for (int idx = 0; idx < MAX_REGS; idx++)
        ages[idx] = tab->regs[idx].age;

    snprintf(value, sizeof value, "$%02X", vid->d800);
    snprintf(meaning, sizeof meaning, "write-only: bit 0 %d (64 x 16), 1 %d (colour), 2-3 %d%d (ROM banks, unwired), 4 %d (DAC)",
             vid->d800 & 1, (vid->d800 >> 1) & 1, (vid->d800 >> 2) & 1, (vid->d800 >> 3) & 1, (vid->d800 >> 4) & 1);
    reg_set(tab, &num, "$D800", 0xD800, vid->d800, value, meaning);
    snprintf(value, sizeof value, "%d x %d", vid->cols, vid->rows);
    snprintf(meaning, sizeof meaning, "%s characters; the TV shows %d x %d from column %d row %d",
             vid->wide ? "64 x 16" : "32 x 32", vid->vis_cols, vid->vis_rows, vid->vis_col0, vid->vis_row0);
    reg_set(tab, &num, "MODE", -1, vid->d800 & 1, value, meaning);
    snprintf(value, sizeof value, "%s", vid->color_on ? "on" : "off");
    snprintf(meaning, sizeof meaning, "%s",
             !vid->has630 ? "no Model 630: the display is one colour"
             : vid->color_on ? "the 630's colour memory colours each cell" : "a 630 is fitted but $D800 bit 1 is clear");
    reg_set(tab, &num, "COLOUR", -1, (vid->d800 >> 1) & 1, value, meaning);
    snprintf(value, sizeof value, "%s", vid->dac_on ? "on" : "off");
    snprintf(meaning, sizeof meaning, "the 8-bit DAC on $DF00 is %s; input $%02X", vid->dac_on ? "enabled" : "disabled",
             iost->dac_value);
    reg_set(tab, &num, "DAC", -1, (vid->d800 >> 4) & 1, value, meaning);
    snprintf(value, sizeof value, "$%02X", iost->tone_div);
    snprintf(meaning, sizeof meaning, "630 tone divisor: %d -> %s", iost->tone_div,
             iost->tone_div ? "49152 / divisor Hz" : "no tone");
    if (iost->tone_div)
        snprintf(meaning, sizeof meaning, "630 tone divisor %d: %d.%d Hz%s", iost->tone_div, 49152 / iost->tone_div,
                 (49152 * 10 / iost->tone_div) % 10, iost->tone_on ? "" : " (tone is off)");
    reg_set(tab, &num, "$F7C0", 0xF7C0, iost->tone_div, value, meaning);
    snprintf(value, sizeof value, "$%02X", iost->ctl630);
    snprintf(meaning, sizeof meaning, "630 control: AC %d, tone %s, modem select %d", iost->ctl630 & 1,
             (iost->ctl630 & 2) ? "on" : "off", (iost->ctl630 >> 2) & 1);
    reg_set(tab, &num, "$F7E0", 0xF7E0, iost->ctl630, value, meaning);
    snprintf(value, sizeof value, "$%02X", iost->row_select);
    snprintf(meaning, sizeof meaning, "keyboard row select (and the DAC's input); reads as $%02X", iost->reads_as);
    reg_set(tab, &num, "$DF00", 0xDF00, iost->row_select, value, meaning);

    /* ages: refreshes since the value last changed */
    for (int idx = 0; idx < num; idx++)
    {
        if (!tab->regs_primed)
            tab->regs[idx].age = OSIVID_REG_FADE;
        else if (strcmp(tab->prev_val[idx], tab->regs[idx].value) != 0)
            tab->regs[idx].age = 0;
        else
            tab->regs[idx].age = ages[idx] < OSIVID_REG_FADE ? ages[idx] + 1 : OSIVID_REG_FADE;
        snprintf(tab->prev_val[idx], sizeof tab->prev_val[idx], "%s", tab->regs[idx].value);
    }
    tab->nregs = num;
    tab->regs_primed = 1;

    /* the newest write to each register from the I/O log ($D800 and the
     * derived rows share its write) */
    got = tab->ioev ? osidebug_io_events(tab->dbg, tab->ioev, IO_N) : 0;
    for (int idx = 0; idx < num; idx++)
    {
        const int addr = tab->regs[idx].addr >= 0 ? tab->regs[idx].addr
                         : idx >= 1 && idx <= 3 ? 0xD800 : -1;
        for (int pos = got - 1; addr >= 0 && pos >= 0; pos--)
            if (tab->ioev[pos].is_write && tab->ioev[pos].addr == addr)
            {
                snprintf(tab->regs[idx].last, sizeof tab->regs[idx].last, "frame %u pc $%04X", tab->ioev[pos].frame,
                         tab->ioev[pos].pc);
                break;
            }
    }
}

static void build_colours(osivid_tab *tab)
{
    long uses[16];
    const osivid_pixel *pixp = osivid_tab_pixel(tab);
    const int cols = tab->vid.cols, rows = tab->vid.rows;

    memset(uses, 0, sizeof uses);
    for (int row = tab->vid.vis_row0; row < tab->vid.vis_row0 + tab->vid.vis_rows && row < rows; row++)
        for (int col = tab->vid.vis_col0; col < tab->vid.vis_col0 + tab->vid.vis_cols && col < cols; col++)
            uses[tab->cram[row * cols + col] & 15]++;
    for (int nib = 0; nib < 16; nib++)
    {
        osivid_swatch *swat = &tab->swat[nib];

        memset(swat, 0, sizeof *swat);
        swat->nibble = nib;
        swat->name = osidebug_color_name(nib);
        swat->fg = osidebug_color_rgb(nib, 1) | 0xFF000000u;
        swat->bg = osidebug_color_rgb(nib, 0) | 0xFF000000u;
        swat->cells = uses[nib];
        swat->inspected = pixp && pixp->valid && pixp->glyph < 0 && pixp->cell.color == nib;
    }
}

static void build_rows(osivid_tab *tab, int nlog)
{
    const int lines = row_lines(tab);
    const int cols = tab->vid.cols, nrows = tab->vid.rows;
    const osidebug_video *vid = &tab->vid;
    int beam_row = -1;

    if (nrows > MAX_ROWS)
        return;
    tab->nrows = nrows;
    if (vid->line >= 0)
        beam_row = vid->line / lines;
    for (int row = 0; row < nrows; row++)
    {
        osivid_row *rowp = &tab->rows[row];

        memset(rowp, 0, sizeof *rowp);
        rowp->row = row;
        rowp->scanline = row * lines;
        rowp->visible = row >= vid->vis_row0 && row < vid->vis_row0 + vid->vis_rows;
        rowp->addr = (uint16_t)(OSI_VRAM_BASE_ADDR + row * cols);
        for (int col = 0; col < cols && col < (int)sizeof rowp->text - 1; col++)
            rowp->text[col] = printable(tab->vram[row * cols + col]);
        rowp->last_pc = -1;
        rowp->beam = row == beam_row;
    }
    for (int pos = nlog - 1; pos >= 0; pos--)
    {
        const osidebug_screen_write *wrp = &tab->wlog[pos];
        const int idx = (wrp->addr - OSI_VRAM_BASE_ADDR) & (CELLS - 1);
        const int row = idx / cols;
        osivid_row *rowp;

        if (row >= nrows)
            continue;
        rowp = &tab->rows[row];
        if (rowp->last_pc < 0)
        {
            rowp->last_pc = wrp->pc;
            rowp->last_col = idx % cols;
            rowp->last_frame = wrp->frame;
        }
        if (wrp->frame == vid->frame)
            rowp->writes++;
    }
}

static void build_writes(osivid_tab *tab, int nlog)
{
    const osivid_pixel *pixp = osivid_tab_pixel(tab);
    const int cols = tab->vid.cols ? tab->vid.cols : 32;
    int count = 0;

    for (int pos = 0; pos < nlog; pos++)
    {
        const osidebug_screen_write *wrp = &tab->wlog[pos];
        const int idx = (wrp->addr - OSI_VRAM_BASE_ADDR) & (CELLS - 1);

        if (tab->wfilt.this_frame && wrp->frame != tab->vid.frame)
            continue;
        if (tab->wfilt.changes_only && wrp->value == wrp->old)
            continue;
        if (tab->wfilt.colour_only && wrp->addr < OSI_CRAM_BASE_ADDR)
            continue;
        if (pixp && pixp->valid && pixp->glyph < 0)
        {
            if (tab->wfilt.inspected_cell && idx != pixp->row * cols + pixp->col)
                continue;
            if (tab->wfilt.inspected_row && idx / cols != pixp->row)
                continue;
        }
        tab->wlist[count % OSIVID_WRITES_MAX] = *wrp;
        count++;
    }
    /* keep the newest OSIVID_WRITES_MAX, oldest first */
    if (count > OSIVID_WRITES_MAX)
    {
        osidebug_screen_write *tmp = malloc((size_t)OSIVID_WRITES_MAX * sizeof *tmp);
        if (tmp)
        {
            for (int idx = 0; idx < OSIVID_WRITES_MAX; idx++)
                tmp[idx] = tab->wlist[(count - OSIVID_WRITES_MAX + idx) % OSIVID_WRITES_MAX];
            memcpy(tab->wlist, tmp, (size_t)OSIVID_WRITES_MAX * sizeof *tmp);
            free(tmp);
        }
        count = OSIVID_WRITES_MAX;
    }
    tab->nwrites = count;
}

int osivid_write_text(const osidebug_screen_write *write, char *dst, int dstsz)
{
    int len;

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    if (!write)
        return 0;
    if (write->addr >= OSI_CRAM_BASE_ADDR)
        len = snprintf(dst, (size_t)dstsz, "frame %u line %d pc $%04X  $%04X colour cell %d = $%X (%s) (was $%X)",
                       write->frame, write->line, write->pc, write->addr, write->addr - OSI_CRAM_BASE_ADDR,
                       write->value & 15, osidebug_color_name(write->value), write->old & 15);
    else
    {
        /* the row and column are in the mode of the moment: show the offset */
        const int off = write->addr - OSI_VRAM_BASE_ADDR;
        len = snprintf(dst, (size_t)dstsz, "frame %u line %d pc $%04X  $%04X cell %d = $%02X '%c' (was $%02X)",
                       write->frame, write->line, write->pc, write->addr, off, write->value, printable(write->value),
                       write->old);
    }
    return len < dstsz ? len : dstsz - 1;
}

static void timing_line(osivid_tab *tab, const char *label, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void timing_line(osivid_tab *tab, const char *label, const char *fmt, ...)
{
    char value[96];
    va_list args;

    if (tab->ntiming >= MAX_TIMING)
        return;
    va_start(args, fmt);
    vsnprintf(value, sizeof value, fmt, args);
    va_end(args);
    snprintf(tab->timing_buf[tab->ntiming], sizeof tab->timing_buf[0], "%s\t%s", label, value);
    tab->timing_ptr[tab->ntiming] = tab->timing_buf[tab->ntiming];
    tab->ntiming++;
}

static void build_timing(osivid_tab *tab)
{
    const osidebug_video *vid = &tab->vid;

    tab->ntiming = 0;
    timing_line(tab, "Frame", "%u: %d lines at 60 Hz, every one scanned from the screen memory", vid->frame, vid->lines);
    timing_line(tab, "Beam", "line %d of %d, CPU cycle %d of %d", vid->line, vid->lines, vid->cycle_in_line,
                vid->cycles_per_line);
    timing_line(tab, "Character row", "%d lines (row = line / %d)", row_lines(tab), row_lines(tab));
    timing_line(tab, "CPU", "%u cycles a second, %d a line, %d a frame", tab->cpu_hz, vid->cycles_per_line,
                vid->cycles_per_line * vid->lines);
    timing_line(tab, "Mode", "%d x %d characters, %s", vid->cols, vid->rows,
                vid->color_on ? "630 colour on" : "one colour");
    timing_line(tab, "Visible", "%d x %d cells from column %d row %d", vid->vis_cols, vid->vis_rows, vid->vis_col0,
                vid->vis_row0);
    timing_line(tab, "Writes", "%u this frame so far, %u last frame", vid->writes_frame, vid->writes_last);
    timing_line(tab, "Machine", "%s", tab->stopped ? "stopped" : "running");
}

static void build_status(osivid_tab *tab)
{
    const osidebug_video *vid = &tab->vid;
    const osivid_pixel *pixp = osivid_tab_pixel(tab);
    int len;

    len = snprintf(tab->status, sizeof tab->status, "%s | frame %u | beam line %d of %d (row %d) | %s\n",
                   osivid_view_name(tab->view), vid->frame, vid->line, vid->lines, vid->line / row_lines(tab),
                   tab->stopped ? "stopped" : "running");
    if (pixp && pixp->valid && pixp->glyph >= 0)
        snprintf(tab->status + len, sizeof tab->status - (size_t)len, "glyph $%02X '%c'", pixp->glyph,
                 printable(pixp->glyph));
    else if (pixp && pixp->valid)
        snprintf(tab->status + len, sizeof tab->status - (size_t)len, "row %d column %d = $%02X '%c'%s", pixp->row,
                 pixp->col, pixp->cell.code, printable(pixp->cell.code), pixp->cell.visible ? "" : ", outside the TV's area");
    else
        snprintf(tab->status + len, sizeof tab->status - (size_t)len,
                 "%d x %d characters; %u screen writes this frame so far, %u last frame", vid->cols, vid->rows,
                 vid->writes_frame, vid->writes_last);
}

/* Read the machine and rebuild the tables; 0 when there is none. */
static int gather(osivid_tab *tab)
{
    int nlog;
    osidebug_cpu cpu;

    if (!tab->dbg || !alloc_scratch(tab))
    {
        tab->have = 0;
        snprintf(tab->status, sizeof tab->status, "The machine is not running.");
        return 0;
    }
    osidebug_video_get(tab->dbg, &tab->vid);
    if (tab->vid.cols <= 0 || osidebug_read(tab->dbg, OSI_SPACE_VRAM, 0, tab->vram, CELLS) != CELLS ||
        osidebug_read(tab->dbg, OSI_SPACE_COLOR, 0, tab->cram, CELLS) != CELLS)
    {
        tab->have = 0;
        tab->nregs = tab->ntiming = tab->nwrites = tab->nrows = 0;
        memset(tab->rows, 0, sizeof tab->rows);
        memset(tab->swat, 0, sizeof tab->swat);
        snprintf(tab->status, sizeof tab->status, "The machine is not running.");
        return 0;
    }
    tab->have = 1;
    tab->stopped = osidebug_is_stopped(tab->dbg);
    osidebug_io_get(tab->dbg, &tab->iost);
    osidebug_cpu_get(tab->dbg, &cpu);
    tab->cpu_hz = cpu.cpu_hz;

    if (tab->hovr >= 0)
        locate_any(tab, tab->hovr, tab->hovc, &tab->hover);
    if (tab->pinr >= 0)
        locate_any(tab, tab->pinr, tab->pinc, &tab->pin);

    nlog = osidebug_screen_writes(tab->dbg, NULL, tab->wlog, LOG_N);
    build_regs(tab);
    build_colours(tab);
    build_rows(tab, nlog);
    build_writes(tab, nlog);
    build_timing(tab);
    build_status(tab);
    return 1;
}

static uint64_t tables_signature(const osivid_tab *tab)
{
    uint64_t hash = 14695981039346656037ull;
    const osivid_pixel *pixp = osivid_tab_pixel(tab);

    for (int idx = 0; idx < tab->nregs; idx++)
    {
        hash = fnv(hash, tab->regs[idx].value, strlen(tab->regs[idx].value));
        hash = fnv(hash, tab->regs[idx].meaning, strlen(tab->regs[idx].meaning));
        hash = fnv(hash, tab->regs[idx].last, strlen(tab->regs[idx].last));
        hash = fnv(hash, &tab->regs[idx].age, sizeof tab->regs[idx].age);
    }
    hash = fnv(hash, tab->swat, sizeof tab->swat);
    hash = fnv(hash, tab->rows, sizeof tab->rows);
    hash = fnv(hash, tab->wlist, (size_t)tab->nwrites * sizeof *tab->wlist);
    hash = fnv(hash, tab->status, strlen(tab->status));
    for (int idx = 0; idx < tab->ntiming; idx++)
        hash = fnv(hash, tab->timing_buf[idx], strlen(tab->timing_buf[idx]));
    if (pixp)
        hash = fnv(hash, pixp->text, strlen(pixp->text));
    return hash;
}

/* ---- the picture --------------------------------------------------------------------------- */

static uint64_t picture_signature(const osivid_tab *tab)
{
    uint64_t hash = 14695981039346656037ull;
    const osidebug_video *vid = &tab->vid;
    uint32_t words[8] = { vid->frame, vid->writes_frame, vid->writes_last, vid->d800,
                          (uint32_t)tab->stopped, 0, (uint32_t)tab->iost.tone_div, 0 };

    if (tab->view == OSIVID_V_BEAM || (tab->ovl & OSIVID_OV_BEAM))
        words[5] = (uint32_t)vid->line + 1;
    hash = fnv(hash, words, sizeof words);
    hash = fnv(hash, tab->vram, sizeof tab->vram);
    return fnv(hash, tab->cram, sizeof tab->cram);
}

static int pick_zoom(const osivid_tab *tab, int basew, int baseh)
{
    int zoom = tab->zoom;

    if (zoom == 0)
    {
        zoom = 1;
        for (size_t idx = 1; idx < sizeof k_zooms / sizeof *k_zooms; idx++)
            if (basew * k_zooms[idx] <= tab->vieww && baseh * k_zooms[idx] <= tab->viewh)
                zoom = k_zooms[idx];
    }
    while (zoom > 1 && (long)basew * zoom * (long)baseh * zoom > MAXPIX)
    {
        int lower = 1;

        for (size_t idx = 1; idx < sizeof k_zooms / sizeof *k_zooms; idx++)
            if (k_zooms[idx] < zoom)
                lower = k_zooms[idx];
        zoom = lower;
    }
    return zoom;
}

static void build_picture(osivid_tab *tab)
{
    const int kind = k_view_kind[tab->view];
    int basew = 0, baseh = 0, zoom, wide = 0, high = 0;
    size_t need;
    unsigned flags = 0;

    tab->picw = tab->pich = 0;
    if (!tab->have)
    {
        why_set(tab, "The machine is not running.");
        return;
    }
    osidebug_video_view(tab->dbg, kind, 0, 1, NULL, 0, &basew, &baseh);
    zoom = pick_zoom(tab, basew, baseh);
    need = (size_t)basew * (size_t)zoom * (size_t)baseh * (size_t)zoom;
    if (need > tab->pic_cap)
    {
        uint32_t *grown = realloc(tab->pic, need * sizeof *grown);

        if (!grown)
        {
            why_set(tab, "Out of memory for the picture.");
            return;
        }
        tab->pic = grown;
        tab->pic_cap = need;
    }
    if (tab->ovl & OSIVID_OV_VISIBLE) flags |= OSIDEBUG_F_VISIBLE;
    if (tab->ovl & OSIVID_OV_GRID)    flags |= OSIDEBUG_F_GRID;
    if (tab->ovl & OSIVID_OV_BEAM)    flags |= OSIDEBUG_F_BEAM;
    if (tab->ovl & OSIVID_OV_HEAT)    flags |= OSIDEBUG_F_HEAT;
    if (tab->ovl & OSIVID_OV_DIRTY)   flags |= OSIDEBUG_F_DIRTY;
    if (!osidebug_video_view(tab->dbg, kind, flags, zoom, tab->pic, tab->pic_cap, &wide, &high))
    {
        why_set(tab, "The machine is not running.");
        return;
    }
    for (size_t idx = 0; idx < (size_t)wide * (size_t)high; idx++)
        tab->pic[idx] |= 0xff000000u;
    tab->picw = wide;
    tab->pich = high;
    tab->effzoom = zoom;
    tab->why[0] = '\0';
}

unsigned osivid_tab_refresh(osivid_tab *tab, int force)
{
    unsigned ret = 0;
    uint64_t sig, tsig;

    if (!tab)
        return 0;
    if (!gather(tab))
    {
        why_set(tab, "The machine is not running.");
        tab->picw = tab->pich = 0;
        tab->sig = 0;
        tab->dirty = 1;
        return OSIVID_TAB_OFF | OSIVID_TAB_PICTURE | OSIVID_TAB_TABLES;
    }
    sig = picture_signature(tab);
    if (force || tab->dirty || sig != tab->sig)
    {
        tab->sig = sig;
        tab->dirty = 0;
        build_picture(tab);
        ret |= OSIVID_TAB_PICTURE;
    }
    tsig = tables_signature(tab);
    if (force || tsig != tab->table_sig)
    {
        tab->table_sig = tsig;
        ret |= OSIVID_TAB_TABLES;
    }
    return ret;
}

const uint32_t *osivid_tab_picture(osivid_tab *tab, int *wide, int *high)
{
    if (!tab || !tab->picw)
        return NULL;
    if (wide)
        *wide = tab->picw;
    if (high)
        *high = tab->pich;
    return tab->pic;
}
const char *osivid_tab_why(const osivid_tab *tab) { return tab ? tab->why : ""; }
int osivid_tab_effective_zoom(const osivid_tab *tab) { return tab ? tab->effzoom : 1; }
const char *osivid_tab_status(const osivid_tab *tab) { return tab ? tab->status : ""; }

int osivid_tab_regs(const osivid_tab *tab, const osivid_reg **out)
{
    if (out)
        *out = tab->regs;
    return tab->nregs;
}

int osivid_tab_swatches(const osivid_tab *tab, const osivid_swatch **out)
{
    /* the inspected cell moves between refreshes */
    const osivid_pixel *pixp = osivid_tab_pixel(tab);
    osivid_swatch *swat = ((osivid_tab *)tab)->swat;
    const int count = tab->have ? 16 : 0;

    for (int idx = 0; idx < count; idx++)
        swat[idx].inspected = pixp && pixp->valid && pixp->glyph < 0 && pixp->cell.color == swat[idx].nibble;
    if (out)
        *out = tab->swat;
    return count;
}

int osivid_tab_rows(const osivid_tab *tab, const osivid_row **out)
{
    if (out)
        *out = tab->rows;
    return tab->have ? tab->nrows : 0;
}

int osivid_tab_writes(const osivid_tab *tab, const osidebug_screen_write **out)
{
    if (out)
        *out = tab->wlist;
    return tab->nwrites;
}

int osivid_tab_timing(const osivid_tab *tab, const char *const **lines)
{
    if (lines)
        *lines = (const char *const *)tab->timing_ptr;
    return tab->ntiming;
}

int osivid_tab_beam_permille(const osivid_tab *tab)
{
    return tab && tab->have && tab->vid.lines > 0 ? tab->vid.line * 1000 / tab->vid.lines : 0;
}

int osivid_tab_text(osivid_tab *tab, int section, char *dst, int dstsz)
{
    int num = 0;

#define PUT(...) do { if (num < dstsz) num += snprintf(dst + num, (size_t)(dstsz - num), __VA_ARGS__); } while (0)
    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    if (!tab || !gather(tab))
    {
        PUT("The machine is not running.\n");
        return num < dstsz ? num : dstsz - 1;
    }
    switch (section)
    {
    case OSIVID_S_REGISTERS:
        for (int idx = 0; idx < tab->nregs; idx++)
            PUT("%-7s %-9s %s%s%s\n", tab->regs[idx].name, tab->regs[idx].value, tab->regs[idx].meaning,
                tab->regs[idx].addr >= 0 ? "  last write: " : "", tab->regs[idx].addr >= 0 ? tab->regs[idx].last : "");
        break;
    case OSIVID_S_COLOURS:
        for (int idx = 0; idx < 16; idx++)
            PUT("%2d  %-21s fg #%06X  bg #%06X  %ld visible cells\n", tab->swat[idx].nibble, tab->swat[idx].name,
                tab->swat[idx].fg & 0xffffff, tab->swat[idx].bg & 0xffffff, tab->swat[idx].cells);
        break;
    case OSIVID_S_ROWS:
        for (int idx = 0; idx < tab->nrows; idx++)
        {
            const osivid_row *rowp = &tab->rows[idx];

            PUT("row %2d  line %3d  $%04X  %3d write%s", rowp->row, rowp->scanline, rowp->addr, rowp->writes,
                rowp->writes == 1 ? " " : "s");
            if (rowp->last_pc >= 0)
                PUT("  last pc $%04X col %d frame %u", rowp->last_pc, rowp->last_col, rowp->last_frame);
            PUT("%s%s  |%s|\n", rowp->visible ? "" : "  hidden", rowp->beam ? "  <- beam" : "", rowp->text);
        }
        break;
    case OSIVID_S_WRITES:
        for (int idx = 0; idx < tab->nwrites; idx++)
        {
            char line[160];

            osivid_write_text(&tab->wlist[idx], line, sizeof line);
            PUT("%s\n", line);
        }
        if (!tab->nwrites)
            PUT("no matching writes\n");
        break;
    case OSIVID_S_TIMING:
        for (int idx = 0; idx < tab->ntiming; idx++)
            PUT("%s\n", tab->timing_buf[idx]);
        break;
    default:
        PUT("%s\n", tab->status);
        if (osivid_tab_pixel(tab))
            PUT("%s\n", osivid_tab_pixel(tab)->text);
        else
            PUT("no cell inspected (hover or pin one)\n");
        break;
    }
#undef PUT
    return num < dstsz ? num : dstsz - 1;
}
