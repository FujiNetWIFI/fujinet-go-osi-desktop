/*
 * video.c -- the Model 600's character display and the Model 630's colour.
 *
 * The raster is what the 600's counters scan: 256 lines, each 64 character
 * cells of 8 dots in 64 x 16 mode ($D800 bit 0; a character is 16 lines tall,
 * each glyph line drawn twice) or 32 cells of 16 dots in 32 x 32 mode (each
 * dot drawn twice). The glyphs are chgsup2's 8 x 8, most significant bit on
 * the left, as MAME's osi_v.cpp draws them.
 *
 * The 630's colour: each cell's nibble in $D400-$D7FF, bit 0 inverts the
 * cell, bits 1-3 are red, green and blue. The colour levels come from the
 * 630's output stage as osiemu models it (doc/reveng/osi630.txt): each gun is
 * two open-collector gates into a 470 ohm pull-up and the monitor's 75 ohm
 * load, so a cell's background is a dim version of its colour, and colour 0
 * is the special case of black behind white.
 *
 *   The colour model is ported from osiemu's src/video.c, init_colors_630()
 *   (Copyright (c) 2024 Ivo van Poorten, BSD-2-Clause; see COMPLIANCE.md).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "osi_internal.h"
#include "osi_roms.h"

#include <string.h>

/* ---- the 630's output stage (osiemu) ---- */

#define R_TOP      20.0
#define R_BOTTOM   150.0
#define R_PULLUP   470.0
#define R_LOAD     75.0
#define VCC        5.0
#define V_OUT_MAX  0.700

static double calculate_v(double r_pulldown)
{
    return r_pulldown / (R_PULLUP + r_pulldown) * VCC;
}

static double luminance_shift(double v)
{
    v -= 0.300;
    return v < 0.0 ? 0.0 : v;
}

static double contrast_stretch(double v)
{
    v *= 1.80;
    return v > V_OUT_MAX ? V_OUT_MAX : v;
}

void osi_video_palette_630(uint32_t pal[2][8])
{
    double v00 = calculate_v(1.0 / (1.0 / R_TOP + 1.0 / R_BOTTOM + 1.0 / R_LOAD));
    double vx0 = calculate_v(1.0 / (1.0 / R_BOTTOM + 1.0 / R_LOAD));
    double vxx = calculate_v(R_LOAD);
    v00 = contrast_stretch(luminance_shift(v00));
    vx0 = contrast_stretch(luminance_shift(vx0));
    vxx = contrast_stretch(luminance_shift(vxx));
    unsigned h00 = (unsigned)(v00 / V_OUT_MAX * 0xFF);
    unsigned hx0 = (unsigned)(vx0 / V_OUT_MAX * 0xFF);
    unsigned hxx = (unsigned)(vxx / V_OUT_MAX * 0xFF);

    for (int c = 0; c < 8; c++)
    {
        unsigned bg[3], fg[3];
        for (int j = 0; j < 3; j++)
        {
            if (c == 0)
            {
                bg[j] = h00;        /* 000: the background pulls every gun low */
                fg[j] = hxx;        /* ... and the foreground lets them all float */
            }
            else if (c & (1 << j))
            {
                bg[j] = hx0;
                fg[j] = hxx;
            }
            else
                bg[j] = fg[j] = h00;
        }
        /* j: 0 red (CD1), 1 green (CD2), 2 blue (CD3) */
        pal[0][c] = bg[0] << 16 | bg[1] << 8 | bg[2];
        pal[1][c] = fg[0] << 16 | fg[1] << 8 | fg[2];
    }
}

uint32_t osi_video_phosphor(int phosphor)
{
    switch (phosphor)
    {
    case OSI_PHOSPHOR_GREEN: return 0x33FF66;
    case OSI_PHOSPHOR_AMBER: return 0xFFB000;
    default: return 0xF0F0F0;
    }
}

void osi_video_init(osi_machine_t *m)
{
    osi_video_palette_630(m->palette);
    m->mono_fg = osi_video_phosphor(m->phosphor);
    memset(m->raster, 0, sizeof m->raster);
}

void osi_video_lines(osi_machine_t *m, int from, int to)
{
    const bool wide = m->series2 && (m->d800 & OSI_D800_64X16);
    const bool color = m->has630 && (m->d800 & OSI_D800_COLOR);
    if (to > OSI_RASTER_H)
        to = OSI_RASTER_H;

    for (int y = from; y < to; y++)
    {
        uint32_t *dst = &m->raster[y * OSI_RASTER_W];
        int cols, row, gline;
        if (wide)
        {
            cols = 64;
            row = y >> 4;
            gline = (y >> 1) & 7;
        }
        else
        {
            cols = 32;
            row = y >> 3;
            gline = y & 7;
        }
        for (int cx = 0; cx < cols; cx++)
        {
            const int addr = (row * cols + cx) & (OSI_VRAM_SIZE - 1);
            uint8_t bits = osi_rom_chargen[(m->vram[addr] << 3 | gline) & 0x7FF];
            uint32_t on = m->mono_fg, off = 0;
            if (color)
            {
                const uint8_t c = m->cram[addr] & 0x0F;
                const int inv = c & 1, rgb = (c >> 1) & 7;
                on = m->palette[!inv][rgb];
                off = m->palette[inv][rgb];
            }
            for (int b = 0; b < 8; b++, bits <<= 1)
            {
                const uint32_t px = (bits & 0x80) ? on : off;
                *dst++ = px;
                if (!wide)
                    *dst++ = px;
            }
        }
    }
}
