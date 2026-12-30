/*
 * vidview.c -- what the engine shows of the video: the views (osidebug.h's
 * osidebug_video_view), the hit test, the cell readout, the screen/colour write
 * log, and the prompt's text views of the video, the keyboard, the sound, the
 * cassette and the card.
 *
 * The 600 board scans its 1K of screen memory the whole frame (32 x 32 or
 * 64 x 16 cells) into a 512 x 256 raster; a TV shows a middle part of it.
 * Every picture here is built at its base size into one scratch buffer and
 * scaled up by whole pixels, overlays drawn before the scaling. The raster
 * views come from the engine's own copy of the last finished frame, so the
 * beam view can show "above the beam this frame, the rest last frame" while
 * the machine is stopped halfway down a frame.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "debugger_internal.h"
#include "osi_roms.h"

#define OPAQUE 0xFF000000u

/* ---- geometry ----------------------------------------------------------------- */

typedef struct {
    int wide;               /* 64 x 16 */
    int cols, rows;
    int rcellw, rcellh;             /* a cell in raster pixels */
    int visx, visy, visw, vish;     /* the visible area in raster pixels */
} geom_t;

static void geom_for(const osi_machine_t *mach, uint8_t d800, geom_t *geo)
{
    geo->wide = mach->series2 && (d800 & OSI_D800_64X16);
    geo->cols = geo->wide ? 64 : 32;
    geo->rows = geo->wide ? 16 : 32;
    geo->rcellw = geo->wide ? 8 : 16;
    geo->rcellh = geo->wide ? 16 : 8;
    osi_machine_area_rect(mach->area, geo->wide, &geo->visx, &geo->visy, &geo->visw, &geo->vish);
}

/* ---- colours -------------------------------------------------------------------- */

static uint32_t g_palette[2][8];
static int g_palette_ready;

static void palette_init(void)
{
    if (!g_palette_ready)
    {
        osi_video_palette_630(g_palette);
        g_palette_ready = 1;
    }
}

uint32_t osidebug_color_rgb(int nibble, int foreground)
{
    const int inv = nibble & 1, rgb = (nibble >> 1) & 7;

    palette_init();
    /* a set dot gets palette[!inv], the background palette[inv] */
    return OPAQUE | g_palette[foreground ? !inv : inv][rgb];
}

const char *osidebug_color_name(int nibble)
{
    static const char *const names[16] = {
        "white", "inverse white", "red", "inverse red", "green", "inverse green",
        "yellow", "inverse yellow", "blue", "inverse blue", "magenta", "inverse magenta",
        "cyan", "inverse cyan", "bright white", "inverse bright white",
    };
    return names[nibble & 15];
}

/* How a cell is drawn now. */
static void cell_colors(const osi_machine_t *mach, int idx, uint32_t *fore, uint32_t *back)
{
    const int color = mach->has630 && (mach->d800 & OSI_D800_COLOR);

    if (color)
    {
        const int nib = mach->cram[idx & (OSI_VRAM_SIZE - 1)] & 15;
        *fore = osidebug_color_rgb(nib, 1);
        *back = osidebug_color_rgb(nib, 0);
    }
    else
    {
        *fore = OPAQUE | mach->mono_fg;
        *back = OPAQUE;
    }
}

/* ---- the video state ------------------------------------------------------------- */

void osidebug_video_get(osidebug *dbg, osidebug_video *info)
{
    osi_machine_t *mach;

    (void)dbg;
    memset(info, 0, sizeof *info);
    osi_host_lock();
    mach = osidebug_machine();
    if (mach)
    {
        geom_t geo;
        const int line = osi_machine_line(mach);

        geom_for(mach, mach->d800, &geo);
        info->d800 = mach->d800;
        info->wide = geo.wide;
        info->has630 = mach->has630;
        info->color_on = mach->has630 && (mach->d800 & OSI_D800_COLOR);
        info->dac_on = mach->series2 && (mach->d800 & OSI_D800_DAC);
        info->cols = geo.cols;
        info->rows = geo.rows;
        info->area = mach->area;
        info->vis_col0 = geo.visx / geo.rcellw;
        info->vis_row0 = geo.visy / geo.rcellh;
        info->vis_cols = geo.visw / geo.rcellw;
        info->vis_rows = geo.vish / geo.rcellh;
        info->line = line > OSI_LINES - 1 ? OSI_LINES - 1 : line;
        info->lines = OSI_LINES;
        info->cycles_per_line = (int)mach->cycles_per_line;
        info->cycle_in_line = (int)((mach->cpu.cycles - mach->frame_start) % mach->cycles_per_line);
        info->frame = (uint32_t)mach->frames_done;
        if (mach->vt)
        {
            info->writes_frame = mach->vt->writes_frame;
            info->writes_last = mach->vt->writes_last;
        }
    }
    osi_host_unlock();
}

/* ---- drawing helpers ---------------------------------------------------------------- */

static pthread_mutex_t g_scratch_mtx = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_base[OSIDEBUG_VIEW_MAX_PIXELS];

static void blend(uint32_t *pix, uint32_t color, int alpha)
{
    const uint32_t src = *pix;
    uint32_t out = OPAQUE;

    for (int shift = 0; shift <= 16; shift += 8)
    {
        const int srcc = (int)((src >> shift) & 255), dstc = (int)((color >> shift) & 255);
        out |= (uint32_t)((srcc * (255 - alpha) + dstc * alpha) / 255) << shift;
    }
    *pix = out;
}

static void fill_rect(uint32_t *img, int wid, int hgt, int posx, int posy, int rwid, int rhgt, uint32_t color, int alpha)
{
    for (int pixy = posy < 0 ? 0 : posy; pixy < posy + rhgt && pixy < hgt; pixy++)
        for (int pixx = posx < 0 ? 0 : posx; pixx < posx + rwid && pixx < wid; pixx++)
        {
            if (alpha >= 255)
                img[pixy * wid + pixx] = color | OPAQUE;
            else
                blend(&img[pixy * wid + pixx], color, alpha);
        }
}

static void frame_rect(uint32_t *img, int wid, int hgt, int posx, int posy, int rwid, int rhgt, uint32_t color)
{
    fill_rect(img, wid, hgt, posx, posy, rwid, 1, color, 255);
    fill_rect(img, wid, hgt, posx, posy + rhgt - 1, rwid, 1, color, 255);
    fill_rect(img, wid, hgt, posx, posy, 1, rhgt, color, 255);
    fill_rect(img, wid, hgt, posx + rwid - 1, posy, 1, rhgt, color, 255);
}

/* the 3 x 5 hex digits of the CELLS view */
static const uint16_t k_hexfont[16] = {
    0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7252,
    0x7BEF, 0x7BCF, 0x2BED, 0x6BAE, 0x3923, 0x6B6E, 0x79A7, 0x79A4,
};

static void hex_digit(uint32_t *img, int wid, int hgt, int posx, int posy, int digit, uint32_t color)
{
    const uint16_t bits = k_hexfont[digit & 15];

    for (int row = 0; row < 5; row++)
        for (int col = 0; col < 3; col++)
            if (bits & (1u << (14 - (row * 3 + col))))
                fill_rect(img, wid, hgt, posx + col, posy + row, 1, 1, color, 255);
}

/* one 8 x 8 glyph, `grow` times as large */
static void draw_glyph(uint32_t *img, int wid, int hgt, int posx, int posy, int code, int grow, uint32_t fore, uint32_t back)
{
    for (int line = 0; line < 8; line++)
    {
        uint8_t bits = osi_rom_chargen[((code & 255) << 3 | line) & 0x7FF];
        for (int dot = 0; dot < 8; dot++, bits = (uint8_t)(bits << 1))
            fill_rect(img, wid, hgt, posx + dot * grow, posy + line * grow, grow, grow, (bits & 0x80) ? fore : back, 255);
    }
}

static void dim_px(uint32_t *pix)
{
    *pix = OPAQUE | ((*pix >> 1) & 0x7F7F7F);
}

/* ---- the views --------------------------------------------------------------------- */

typedef struct {
    int wid, hgt;                /* the picture's base size */
    int orgx, orgy;              /* the raster view's origin (FRAME: the visible area's corner) */
    int cellw, cellh;        /* a cell in this picture */
    int cols, rows;          /* the grid, 0 for CHARSET's 16 x 16 */
    int rastery;             /* raster-based: the picture shows the raster */
} layout_t;

static void layout_for(const osi_machine_t *mach, osidebug_frame_copy *frmcopy, int view, layout_t *lay)
{
    geom_t geo;

    memset(lay, 0, sizeof *lay);
    switch (view)
    {
    case OSIDEBUG_VIEW_FRAME:
        geom_for(mach, frmcopy->valid ? frmcopy->d800 : mach->d800, &geo);
        lay->wid = mach->fb_w;
        lay->hgt = mach->fb_h;
        lay->orgx = geo.visx;
        lay->orgy = geo.visy;
        lay->cellw = geo.rcellw;
        lay->cellh = geo.rcellh;
        lay->cols = geo.cols;
        lay->rows = geo.rows;
        lay->rastery = 1;
        break;
    case OSIDEBUG_VIEW_RASTER:
    case OSIDEBUG_VIEW_BEAM:
        geom_for(mach, frmcopy->valid ? frmcopy->d800 : mach->d800, &geo);
        lay->wid = OSI_RASTER_W;
        lay->hgt = OSI_RASTER_H;
        lay->cellw = geo.rcellw;
        lay->cellh = geo.rcellh;
        lay->cols = geo.cols;
        lay->rows = geo.rows;
        lay->rastery = 1;
        break;
    case OSIDEBUG_VIEW_CELLS:
    case OSIDEBUG_VIEW_COLORS:
        geom_for(mach, mach->d800, &geo);
        lay->cellw = geo.rcellw;
        lay->cellh = 16;
        lay->cols = geo.cols;
        lay->rows = geo.rows;
        lay->wid = geo.cols * lay->cellw;
        lay->hgt = geo.rows * lay->cellh;
        break;
    case OSIDEBUG_VIEW_CHARSET:
        lay->cellw = lay->cellh = 16;
        lay->cols = lay->rows = 16;
        lay->wid = lay->hgt = 256;
        break;
    default:
        break;
    }
}

/* the raster rectangle (FRAME: picture) of the cell (row, col) */
static void cell_rect(const layout_t *lay, int row, int col, int *posx, int *posy)
{
    *posx = col * lay->cellw - lay->orgx;
    *posy = row * lay->cellh - lay->orgy;
}

static void draw_overlays(const osi_machine_t *mach, osidebug_frame_copy *frmcopy, int view, unsigned flags,
                          const layout_t *lay, uint32_t *img)
{
    const int cellview = view == OSIDEBUG_VIEW_CELLS || view == OSIDEBUG_VIEW_COLORS;
    geom_t live;

    geom_for(mach, mach->d800, &live);
    if (view == OSIDEBUG_VIEW_CHARSET)
    {
        if (flags & OSIDEBUG_F_GRID)
            for (int idx = 1; idx < 16; idx++)
            {
                fill_rect(img, lay->wid, lay->hgt, idx * 16, 0, 1, lay->hgt, 0xFF8080, 90);
                fill_rect(img, lay->wid, lay->hgt, 0, idx * 16, lay->wid, 1, 0xFF8080, 90);
            }
        return;
    }
    if (flags & OSIDEBUG_F_HEAT && mach->vt)
    {
        for (int row = 0; row < lay->rows; row++)
            for (int col = 0; col < lay->cols; col++)
            {
                const int idx = row * lay->cols + col;
                const int heat = mach->vt->heat[idx] + mach->vt->heat[OSI_VRAM_SIZE + idx];
                int posx, posy;
                if (!heat)
                    continue;
                cell_rect(lay, row, col, &posx, &posy);
                fill_rect(img, lay->wid, lay->hgt, posx, posy, lay->cellw, lay->cellh, 0xFF2020,
                          heat * 40 + 60 > 200 ? 200 : heat * 40 + 60);
            }
    }
    if (flags & OSIDEBUG_F_DIRTY && mach->vt)
    {
        for (int row = 0; row < lay->rows; row++)
            for (int col = 0; col < lay->cols; col++)
            {
                const int idx = row * lay->cols + col;
                int posx, posy;
                if (mach->vram[idx] == mach->vt->frame_vram[idx] &&
                    (mach->cram[idx] & 15) == (mach->vt->frame_cram[idx] & 15))
                    continue;
                cell_rect(lay, row, col, &posx, &posy);
                fill_rect(img, lay->wid, lay->hgt, posx, posy, lay->cellw, lay->cellh, 0x20C0FF, 110);
            }
    }
    if (flags & OSIDEBUG_F_GRID)
    {
        for (int col = 1; col < lay->cols; col++)
        {
            int posx, posy;
            cell_rect(lay, 0, col, &posx, &posy);
            fill_rect(img, lay->wid, lay->hgt, posx, 0, 1, lay->hgt, 0x80FF80, 80);
        }
        for (int row = 1; row < lay->rows; row++)
        {
            int posx, posy;
            cell_rect(lay, row, 0, &posx, &posy);
            fill_rect(img, lay->wid, lay->hgt, 0, posy, lay->wid, 1, 0x80FF80, 80);
        }
    }
    if (flags & OSIDEBUG_F_VISIBLE)
    {
        if (view == OSIDEBUG_VIEW_RASTER || view == OSIDEBUG_VIEW_BEAM)
        {
            geom_t geo;
            geom_for(mach, frmcopy->valid ? frmcopy->d800 : mach->d800, &geo);
            frame_rect(img, lay->wid, lay->hgt, geo.visx, geo.visy, geo.visw, geo.vish, 0xFFE000);
        }
        else if (cellview)
            frame_rect(img, lay->wid, lay->hgt, live.visx / live.rcellw * lay->cellw, live.visy / live.rcellh * lay->cellh,
                       live.visw / live.rcellw * lay->cellw, live.vish / live.rcellh * lay->cellh, 0xFFE000);
    }
    if (flags & OSIDEBUG_F_BEAM)
    {
        int line = osi_machine_line(mach);
        if (line > OSI_LINES - 1)
            line = OSI_LINES - 1;
        if (lay->rastery)
        {
            const int posy = line - lay->orgy;
            if (posy >= 0 && posy < lay->hgt)
                fill_rect(img, lay->wid, lay->hgt, 0, posy, lay->wid, 1, 0xFF4040, 255);
        }
        else if (cellview)
        {
            const int row = line / live.rcellh;
            const int posy = row * lay->cellh + (line % live.rcellh) * lay->cellh / live.rcellh;
            fill_rect(img, lay->wid, lay->hgt, 0, posy, lay->wid, 1, 0xFF4040, 255);
        }
    }
}

/* Builds the picture at its base size into img (lay->w x lay->h). */
static void build_view(const osi_machine_t *mach, osidebug_frame_copy *frmcopy, int view, const layout_t *lay,
                       uint32_t *img)
{
    switch (view)
    {
    case OSIDEBUG_VIEW_FRAME:
        for (int idx = 0; idx < lay->wid * lay->hgt; idx++)
            img[idx] = OPAQUE | mach->fb[idx];
        break;
    case OSIDEBUG_VIEW_RASTER:
        for (int idx = 0; idx < OSI_RASTER_W * OSI_RASTER_H; idx++)
            img[idx] = OPAQUE | (frmcopy->valid ? frmcopy->raster[idx] : mach->raster[idx]);
        break;
    case OSIDEBUG_VIEW_BEAM:
    {
        /* lines the beam has passed this frame are the live raster, the rest
         * is the last frame's, dimmed */
        const int done = mach->line_done < 0 ? 0 : mach->line_done > OSI_LINES ? OSI_LINES : mach->line_done;
        for (int posy = 0; posy < OSI_RASTER_H; posy++)
            for (int posx = 0; posx < OSI_RASTER_W; posx++)
            {
                const int idx = posy * OSI_RASTER_W + posx;
                if (posy < done)
                    img[idx] = OPAQUE | mach->raster[idx];
                else
                {
                    img[idx] = OPAQUE | (frmcopy->valid ? frmcopy->raster[idx] : mach->raster[idx]);
                    dim_px(&img[idx]);
                }
            }
        break;
    }
    case OSIDEBUG_VIEW_CELLS:
    case OSIDEBUG_VIEW_COLORS:
    {
        geom_t geo;
        geom_for(mach, mach->d800, &geo);
        for (int row = 0; row < lay->rows; row++)
            for (int col = 0; col < lay->cols; col++)
            {
                const int idx = row * lay->cols + col;
                const int vis = col >= geo.visx / geo.rcellw && col < (geo.visx + geo.visw) / geo.rcellw &&
                                row >= geo.visy / geo.rcellh && row < (geo.visy + geo.vish) / geo.rcellh;
                const int posx = col * lay->cellw, posy = row * lay->cellh;
                const uint8_t code = mach->vram[idx];

                if (view == OSIDEBUG_VIEW_CELLS)
                {
                    uint32_t fore, back;
                    cell_colors(mach, idx, &fore, &back);
                    fill_rect(img, lay->wid, lay->hgt, posx, posy, lay->cellw, lay->cellh, vis ? 0x1C1C2C : 0x101010, 255);
                    draw_glyph(img, lay->wid, lay->hgt, posx, posy, code, 1, fore, back);
                    hex_digit(img, lay->wid, lay->hgt, posx, posy + 9, code >> 4, vis ? 0xC0C0C0 : 0x707070);
                    hex_digit(img, lay->wid, lay->hgt, posx + 4, posy + 9, code & 15, vis ? 0xC0C0C0 : 0x707070);
                }
                else
                {
                    const int nib = mach->cram[idx] & 15;
                    fill_rect(img, lay->wid, lay->hgt, posx, posy, lay->cellw, lay->cellh, osidebug_color_rgb(nib, 0), 255);
                    fill_rect(img, lay->wid, lay->hgt, posx + 3, posy + 4, lay->cellw - 6, lay->cellh - 8,
                              osidebug_color_rgb(nib, 1), 255);
                    if (!vis)
                        for (int pixy = posy; pixy < posy + lay->cellh; pixy++)
                            for (int pixx = posx; pixx < posx + lay->cellw; pixx++)
                                if (((pixx + pixy) & 1) == 0)
                                    dim_px(&img[pixy * lay->wid + pixx]);
                }
            }
        break;
    }
    case OSIDEBUG_VIEW_CHARSET:
        for (int code = 0; code < 256; code++)
            draw_glyph(img, lay->wid, lay->hgt, (code & 15) * 16, (code >> 4) * 16, code, 2, OPAQUE | mach->mono_fg,
                       ((code & 15) + (code >> 4)) & 1 ? 0xFF161616 : 0xFF0C0C0C);
        break;
    default:
        break;
    }
}

int osidebug_video_view(osidebug *dbg, int view, unsigned flags, int scale, uint32_t *dst, size_t cap,
                        int *wid, int *hgt)
{
    osi_machine_t *mach;
    layout_t lay;
    int good = 0;

    if (!dbg || view < 0 || view > OSIDEBUG_VIEW_CHARSET)
        return 0;
    if (scale < 1)
        scale = 1;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach)
    {
        layout_for(mach, osidebug_frame_of(dbg), view, &lay);
        if (wid)
            *wid = lay.wid * scale;
        if (hgt)
            *hgt = lay.hgt * scale;
        if (!dst)
            good = 1;
        else if ((size_t)lay.wid * (size_t)scale * (size_t)lay.hgt * (size_t)scale <= cap)
        {
            pthread_mutex_lock(&g_scratch_mtx);
            build_view(mach, osidebug_frame_of(dbg), view, &lay, g_base);
            draw_overlays(mach, osidebug_frame_of(dbg), view, flags, &lay, g_base);
            if (scale == 1)
                memcpy(dst, g_base, (size_t)lay.wid * (size_t)lay.hgt * sizeof *dst);
            else
                for (int posy = 0; posy < lay.hgt * scale; posy++)
                    for (int posx = 0; posx < lay.wid * scale; posx++)
                        dst[posy * lay.wid * scale + posx] = g_base[(posy / scale) * lay.wid + posx / scale];
            pthread_mutex_unlock(&g_scratch_mtx);
            good = 1;
        }
    }
    osi_host_unlock();
    return good;
}

int osidebug_video_hit(osidebug *dbg, int view, int posx, int posy, int scale, int *row, int *col)
{
    osi_machine_t *mach;
    layout_t lay;
    int result = -1;

    if (!dbg || view < 0 || view > OSIDEBUG_VIEW_CHARSET || posx < 0 || posy < 0)
        return -1;
    if (scale < 1)
        scale = 1;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach)
    {
        layout_for(mach, osidebug_frame_of(dbg), view, &lay);
        posx /= scale;
        posy /= scale;
        if (posx < lay.wid && posy < lay.hgt)
        {
            const int cellx = (posx + lay.orgx) / lay.cellw, celly = (posy + lay.orgy) / lay.cellh;
            if (cellx < lay.cols && celly < lay.rows)
            {
                if (row)
                    *row = celly;
                if (col)
                    *col = cellx;
                result = celly * lay.cols + cellx;
            }
        }
    }
    osi_host_unlock();
    return result;
}

int osidebug_cell_get(osidebug *dbg, int row, int col, osidebug_cell *info)
{
    osi_machine_t *mach;
    int res = -1;

    (void)dbg;
    memset(info, 0, sizeof *info);
    info->last_pc = -1;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach)
    {
        geom_t geo;
        geom_for(mach, mach->d800, &geo);
        if (row >= 0 && row < geo.rows && col >= 0 && col < geo.cols)
        {
            const int idx = row * geo.cols + col;
            const osi_vtrack_t *vtr = mach->vt;

            info->row = row;
            info->col = col;
            info->addr = (uint16_t)(OSI_VRAM_BASE + idx);
            info->visible = col >= geo.visx / geo.rcellw && col < (geo.visx + geo.visw) / geo.rcellw && row >= geo.visy / geo.rcellh &&
                         row < (geo.visy + geo.vish) / geo.rcellh;
            info->code = mach->vram[idx];
            info->color = mach->has630 ? mach->cram[idx] & 15 : -1;
            cell_colors(mach, idx, &info->fg, &info->bg);
            if (vtr)
            {
                const uint32_t wscreen = vtr->cell[idx].writes, wcolor = vtr->cell[OSI_VRAM_SIZE + idx].writes;
                int pick = idx;

                info->writes = wscreen + wcolor;
                if (wcolor && (!wscreen || vtr->cell[OSI_VRAM_SIZE + idx].cycle > vtr->cell[idx].cycle))
                    pick = OSI_VRAM_SIZE + idx;
                if (vtr->cell[pick].writes)
                {
                    info->last_pc = vtr->cell[pick].pc;
                    info->last_frame = vtr->cell[pick].frame;
                    info->last_line = vtr->cell[pick].line;
                    info->last_cycle = vtr->cell[pick].cycle;
                    info->last_old = vtr->cell[pick].old;
                }
            }
            res = 0;
        }
    }
    osi_host_unlock();
    return res;
}

int osidebug_screen_writes(osidebug *dbg, const osidebug_screen_filter *filter,
                           osidebug_screen_write *out, int max)
{
    osi_machine_t *mach;
    int num = 0;

    (void)dbg;
    if (!out || max <= 0)
        return 0;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach && mach->vt)
    {
        const osi_vtrack_t *vtr = mach->vt;
        const uint64_t have = vtr->total < OSI_VWRITE_RING ? vtr->total : OSI_VWRITE_RING;
        const uint32_t frame = (uint32_t)mach->frames_done;
        const uint16_t low = filter ? filter->low : OSI_VRAM_BASE;
        const uint16_t high = filter ? filter->high : OSI_CTRL_ADDR - 1;

        /* newest first, then put in oldest-first order */
        for (uint64_t idx = 0; idx < have && num < max; idx++)
        {
            const osi_vwrite_t *wid = &vtr->ring[(vtr->total - 1 - idx) & (OSI_VWRITE_RING - 1)];
            if (wid->addr < low || wid->addr > high)
                continue;
            if (filter && filter->changes_only && wid->value == wid->old)
                continue;
            if (filter && filter->this_frame && wid->frame != frame)
                continue;
            out[num].cycle = wid->cycle;
            out[num].frame = wid->frame;
            out[num].line = wid->line;
            out[num].pc = wid->pc;
            out[num].addr = wid->addr;
            out[num].value = wid->value;
            out[num].old = wid->old;
            num++;
        }
        for (int idx = 0; idx < num / 2; idx++)
        {
            const osidebug_screen_write tmp = out[idx];
            out[idx] = out[num - 1 - idx];
            out[num - 1 - idx] = tmp;
        }
    }
    osi_host_unlock();
    return num;
}

void osidebug_screen_writes_clear(osidebug *dbg)
{
    osi_machine_t *mach;

    if (!dbg)
        return;
    osi_host_lock();
    mach = osidebug_machine();
    if (mach && mach->vt)
        mach->vt->total = 0;
    osi_host_unlock();
}

/* ---- the prompt's text views ------------------------------------------------------ */

typedef struct {
    char *dst;
    int cap, len;
} textbuf;

static void put(textbuf *tbuf, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(textbuf *tbuf, const char *fmt, ...)
{
    va_list args;
    int num;

    if (tbuf->len >= tbuf->cap - 1)
        return;
    va_start(args, fmt);
    num = vsnprintf(tbuf->dst + tbuf->len, (size_t)(tbuf->cap - tbuf->len), fmt, args);
    va_end(args);
    if (num > 0)
        tbuf->len += num < tbuf->cap - tbuf->len ? num : tbuf->cap - tbuf->len - 1;
}

int osidebug_text_video(osidebug *dbg, char *dst, int dstsz)
{
    textbuf tbuf = { dst, dstsz, 0 };
    osidebug_video vid;

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    osidebug_video_get(dbg, &vid);
    if (!vid.cols)
        return snprintf(dst, (size_t)dstsz, "The machine is not running.\n");
    put(&tbuf, "$D800 = $%02X: %d x %d characters%s%s%s\n", vid.d800, vid.cols, vid.rows,
        vid.color_on ? ", colour on" : "", vid.dac_on ? ", DAC on" : "", vid.has630 ? " (630 fitted)" : "");
    put(&tbuf, "visible: %d x %d cells from column %d row %d (area %d)\n", vid.vis_cols, vid.vis_rows, vid.vis_col0,
        vid.vis_row0, vid.area);
    put(&tbuf, "beam: line %d of %d, CPU cycle %d of %d; frame %u\n", vid.line, vid.lines, vid.cycle_in_line,
        vid.cycles_per_line, vid.frame);
    put(&tbuf, "screen/colour writes: %u this frame so far, %u last frame\n", vid.writes_frame, vid.writes_last);
    return tbuf.len;
}

int osidebug_text_screen(osidebug *dbg, int row, char *dst, int dstsz)
{
    textbuf tbuf = { dst, dstsz, 0 };
    osidebug_video vid;

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    osidebug_video_get(dbg, &vid);
    if (row < 0 || row >= vid.rows)
    {
        /* the visible screen as text */
        osi_host_screen_text(dst, dstsz);
        return (int)strlen(dst);
    }
    {
        uint8_t cells[64];
        char text[65];

        osidebug_read(dbg, OSI_SPACE_VRAM, (uint32_t)(row * vid.cols), cells, vid.cols);
        for (int idx = 0; idx < vid.cols; idx++)
            text[idx] = cells[idx] >= 0x20 && cells[idx] < 0x7F ? (char)cells[idx] : '.';
        text[vid.cols] = '\0';
        put(&tbuf, "row %d  $%04X:", row, OSI_VRAM_BASE + row * vid.cols);
        for (int idx = 0; idx < vid.cols; idx++)
            put(&tbuf, "%s%02X", idx && idx % 16 == 0 ? "\n                " : " ", cells[idx]);
        put(&tbuf, "\n  |%s|\n", text);
    }
    return tbuf.len;
}

int osidebug_text_keys(osidebug *dbg, char *dst, int dstsz)
{
    textbuf tbuf = { dst, dstsz, 0 };
    osidebug_io iost;

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    osidebug_io_get(dbg, &iost);
    put(&tbuf, "row select $%02X  reads as $%02X%s%s\n", iost.row_select, iost.reads_as,
        iost.shift_lock ? "  SHIFT LOCK" : "", iost.break_held ? "  BREAK held" : "");
    for (int row = 0; row < 8; row++)
        put(&tbuf, "row %d: %02X%s\n", row, iost.matrix[row], iost.row_select & (1 << row) ? "" : "  <- selected");
    return tbuf.len;
}

int osidebug_text_sound(osidebug *dbg, char *dst, int dstsz)
{
    textbuf tbuf = { dst, dstsz, 0 };
    osidebug_io iost;

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    osidebug_io_get(dbg, &iost);
    put(&tbuf, "DAC %s, input $%02X (the keyboard row select)\n", iost.dac_on ? "on" : "off", iost.dac_value);
    put(&tbuf, "630 tone %s: divisor $%02X (%d), %d Hz; $F7E0 = $%02X\n", iost.tone_on ? "on" : "off", iost.tone_div,
        iost.tone_div, iost.tone_hz, iost.ctl630);
    put(&tbuf, "%llu audio samples since power-on\n", (unsigned long long)iost.audio_samples);
    return tbuf.len;
}

int osidebug_text_tape(osidebug *dbg, char *dst, int dstsz)
{
    textbuf tbuf = { dst, dstsz, 0 };
    osidebug_io iost;

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    osidebug_io_get(dbg, &iost);
    put(&tbuf, "cassette ACIA: CR $%02X SR $%02X RDR $%02X TDR $%02X, %d baud\n", iost.acia_cr, iost.acia_sr,
        iost.acia_rdr, iost.acia_tdr, iost.baud);
    if (iost.tape_playing)
        put(&tbuf, "playing: byte %u of %u\n", iost.tape_pos, iost.tape_len);
    else if (iost.tape_recording)
        put(&tbuf, "recording: %u bytes\n", iost.tape_recorded);
    else
        put(&tbuf, "the tape is stopped\n");
    return tbuf.len;
}

int osidebug_text_card(osidebug *dbg, char *dst, int dstsz)
{
    textbuf tbuf = { dst, dstsz, 0 };
    osidebug_card crd;
    char info[160];

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    osidebug_card_get(dbg, &crd);
    osidebug_card_info(dbg, info, sizeof info);
    put(&tbuf, "%s\n", info);
    if (crd.present)
        put(&tbuf, "enabled $%02X (RAM blocks %d%d%d, floppy %d)  saved $%02X  forced off $%02X  prefs $%02X%s%s%s\n",
            crd.enabled, crd.enabled & 1, (crd.enabled >> 1) & 1, (crd.enabled >> 2) & 1, (crd.enabled >> 3) & 1, crd.saved,
            crd.forced_off, crd.prefs, crd.prefs & 1 ? "  48x12" : "", crd.prefs & 2 ? "  colour" : "",
            crd.prefs & 4 ? "  32x28" : "");
    return tbuf.len;
}

int osidebug_text_floppy(osidebug *dbg, char *dst, int dstsz)
{
    textbuf tbuf = { dst, dstsz, 0 };
    osidebug_card crd;

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    osidebug_card_get(dbg, &crd);
    if (!crd.present)
        return snprintf(dst, (size_t)dstsz, "No FujiNet card.\n");
    put(&tbuf, "PIA: ORA $%02X DDRA $%02X CRA $%02X  ORB $%02X DDRB $%02X CRB $%02X  port A reads $%02X\n",
        crd.pia_ora, crd.pia_ddra, crd.pia_cra, crd.pia_orb, crd.pia_ddrb, crd.pia_crb, crd.pia_in_a);
    put(&tbuf, "drive %c selected; tracks A %d B %d C %d D %d; disks %s%s%s%s; write-protected mask $%X\n", 'A' + crd.drive,
        crd.track[0], crd.track[1], crd.track[2], crd.track[3], crd.present_mask & 1 ? "A" : "-",
        crd.present_mask & 2 ? "B" : "-", crd.present_mask & 4 ? "C" : "-", crd.present_mask & 8 ? "D" : "-", crd.wprot_mask);
    put(&tbuf, "head %s%s; index %s; %d us into the revolution; slot %d\n", crd.head_loaded ? "loaded" : "up",
        crd.writing ? ", writing" : "", crd.index ? "under the sensor" : "away", (int)crd.rev_pos_us, crd.slot);
    put(&tbuf, "ACIA: CR $%02X SR $%02X RDR $%02X; track %s\n", crd.acia_cr, crd.acia_sr, crd.acia_rdr,
        crd.track_loaded ? "loaded" : "not loaded");
    return tbuf.len;
}

int osidebug_text_pipe(osidebug *dbg, char *dst, int dstsz)
{
    textbuf tbuf = { dst, dstsz, 0 };
    osidebug_card crd;

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    osidebug_card_get(dbg, &crd);
    if (!crd.present)
        return snprintf(dst, (size_t)dstsz, "No FujiNet card.\n");
    put(&tbuf, "STATUS $%02X: %s%s  %d byte%s waiting in GETC, %d queued from PUTC\n", crd.pipe_status,
        crd.pipe_status & 0x80 ? "data available" : "empty", crd.pipe_status & 1 ? ", TX full" : "", crd.pipe_avail,
        crd.pipe_avail == 1 ? "" : "s", crd.pipe_tx);
    put(&tbuf, "TICK $%02X; link %s (%s)\n", crd.tick, crd.link_up ? "up" : "down",
        crd.link_state == 0 ? "idle" : crd.link_state == 1 ? "waiting for a reply" : "orphaned");
    return tbuf.len;
}

int osidebug_text_stack(osidebug *dbg, char *dst, int dstsz)
{
    textbuf tbuf = { dst, dstsz, 0 };
    osidebug_cpu cpu;
    uint8_t page[256];

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    osidebug_cpu_get(dbg, &cpu);
    osidebug_read(dbg, OSI_SPACE_CPU, 0x0100, page, 256);
    put(&tbuf, "S=$%02X: %d byte%s on the stack", cpu.s, 0xFF - cpu.s, 0xFF - cpu.s == 1 ? "" : "s");
    for (int idx = cpu.s + 1, num = 0; idx <= 0xFF && num < 32; idx++, num++)
        put(&tbuf, "%s%02X", num % 16 == 0 ? "\n  " : " ", page[idx]);
    put(&tbuf, "\n");
    return tbuf.len;
}
