/*
 * machine.c -- the Challenger 1P: the memory map, the keyboard, $D800, the
 * 630's registers, BREAK, the frame and the beam. See osi_internal.h.
 *
 * The map (MAME's c1p and c1pfn drivers, the 600 schematic):
 *   $0000-$1FFF  the 600's RAM (4K or 8K)
 *   $2000-$7FFF  the FujiNet card's 24K (osi_card_*), where a 610's would be
 *   $A000-$BFFF  BASIC
 *   $C000-$C0FF  the card's floppy PIA and ACIA (the 610's)
 *   $C200-$C203  the card's FujiBus pipe
 *   $D000-$D3FF  the screen
 *   $D400-$D7FF  the 630's colour memory: 4 bits a cell, the rest open bus
 *   $D800        the 600 rev D's control register (write-only)
 *   $DF00        the keyboard: write the row select (and the DAC), read the columns
 *   $F000-$F001  the cassette ACIA
 *   $F7C0, $F7E0 the 630's tone divisor and control
 *   $F800-$FFFF  the SYN600 monitor
 * Anything else reads as the last byte on the bus.
 *
 * The keyboard is MAME's osi600 matrix, active low both ways: a 0 in the row
 * select picks the row, a 0 in a column is a key down. Row 0 holds the
 * modifiers: SHIFT LOCK (a latching key), right and left SHIFT, ESC, CTRL and
 * REPEAT. BREAK is wired to the 6502's RESET.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "osi_internal.h"
#include "osi_roms.h"

#include <stdlib.h>
#include <string.h>

/* ---- the bus ---- */

static inline uint32_t card_now(const osi_machine_t *m)
{
    return (uint32_t)(m->cpu.cycles * 1000000ull / m->cpu_hz);
}

uint32_t osi_machine_card_now(const osi_machine_t *m)
{
    return card_now(m);
}

static inline bool card_decodes(uint16_t a)
{
    return (a >= 0x2000 && a < 0x8000) || (a & 0xFF00) == 0xC000 || (a & 0xFFFC) == 0xC200;
}

static uint8_t keyboard_read(const osi_machine_t *m)
{
    uint8_t data = 0xFF;
    for (int row = 0; row < 8; row++)
        if (!(m->kbd_latch & (1 << row)))
            data &= (uint8_t)~m->matrix[row];
    return data;
}

static uint8_t mem_read(osi_machine_t *m, uint16_t a, bool peek)
{
    uint8_t v;
    if (m->card && card_decodes(a) &&
        osi_card_read(m->card, a, card_now(m), &v, peek))
        return v;
    if (a < m->ram_size)
        return m->ram[a];
    if (a >= 0xA000 && a < 0xC000)
        return m->rom_basic[a - 0xA000];
    if (a >= 0xF800)
        return m->rom_mon[a - 0xF800];
    if (a >= OSI_VRAM_BASE && a < OSI_CRAM_BASE)
        return m->vram[a - OSI_VRAM_BASE];
    if (a >= OSI_CRAM_BASE && a < OSI_CTRL_ADDR)
        return m->has630 ? (uint8_t)((m->open_bus & 0xF0) | (m->cram[a - OSI_CRAM_BASE] & 0x0F))
                         : m->open_bus;
    if (a == OSI_KBD_ADDR)
    {
        if (!peek)
            m->kbd_reads++;
        return keyboard_read(m);
    }
    if (a == OSI_ACIA_ADDR || a == OSI_ACIA_ADDR + 1)
        return osi_acia_read(m, a & 1, peek);
    return m->open_bus;
}

static void track_video(osi_machine_t *m, uint16_t a, uint8_t old, uint8_t v)
{
    osi_vtrack_t *t = m->vt;
    const uint32_t idx = a - OSI_VRAM_BASE;
    osi_vwrite_t *w = &t->ring[t->total++ & (OSI_VWRITE_RING - 1)];
    w->cycle = m->cpu.cycles;
    w->frame = (uint32_t)m->frames_done;
    w->line = (int16_t)osi_machine_line(m);
    w->pc = m->cpu.op_pc;
    w->addr = a;
    w->value = v;
    w->old = old;
    t->cell[idx].cycle = w->cycle;
    t->cell[idx].frame = w->frame;
    t->cell[idx].writes++;
    t->cell[idx].pc = w->pc;
    t->cell[idx].line = w->line;
    t->cell[idx].old = old;
    if (t->heat[idx] < 255)
        t->heat[idx]++;
    t->writes_frame++;
}

static void mem_write(osi_machine_t *m, uint16_t a, uint8_t v)
{
    if (m->card && card_decodes(a))
    {
        osi_card_write(m->card, a, v, card_now(m));
        return;
    }
    if (a < m->ram_size)
    {
        m->ram[a] = v;
        return;
    }
    if (a >= OSI_VRAM_BASE && a < OSI_CRAM_BASE)
    {
        uint8_t old = m->vram[a - OSI_VRAM_BASE];
        m->vram[a - OSI_VRAM_BASE] = v;
        if (m->vt)
            track_video(m, a, old, v);
        return;
    }
    if (a >= OSI_CRAM_BASE && a < OSI_CTRL_ADDR)
    {
        if (m->has630)
        {
            uint8_t old = m->cram[a - OSI_CRAM_BASE];
            m->cram[a - OSI_CRAM_BASE] = v & 0x0F;
            if (m->vt)
                track_video(m, a, old, v & 0x0F);
        }
        return;
    }
    if (a == OSI_CTRL_ADDR)
    {
        if (m->series2)
        {
            /* a mode change shows from the beam on */
            int line = osi_machine_line(m);
            if (line > m->line_done)
            {
                osi_video_lines(m, m->line_done, line);
                m->line_done = line;
            }
            osi_sound_advance(m, m->cpu.cycles);
            m->d800 = v & 0x1F;
            osi_sound_dac_write(m, m->kbd_latch);
        }
        return;
    }
    if (a == OSI_KBD_ADDR)
    {
        m->kbd_latch = v;
        osi_sound_dac_write(m, v);
        return;
    }
    if (a == OSI_ACIA_ADDR || a == OSI_ACIA_ADDR + 1)
    {
        osi_acia_write(m, a & 1, v);
        return;
    }
    if (m->has630 && a == OSI_TONE_ADDR)
    {
        osi_sound_advance(m, m->cpu.cycles);
        m->tone_div = v;
        return;
    }
    if (m->has630 && a == OSI_630CTL_ADDR)
    {
        osi_sound_advance(m, m->cpu.cycles);
        m->ctl630 = v;
        return;
    }
}

static uint8_t bus_read(void *ctx, uint16_t a)
{
    osi_machine_t *m = ctx;
    if (m->card)
    {
        if (a >= 0xFFFC && a <= 0xFFFD)
            osi_card_vector_read(m->card, a, card_now(m));
        else
            osi_card_other_read(m->card);
    }
    uint8_t v = mem_read(m, a, false);
    m->open_bus = v;
    if (m->bus_hook && !m->hooks_off)
    {
        const bool fetch = m->cpu.pc == (uint16_t)(a + 1) && m->cpu.op_pc == a;
        if (fetch ? (m->watch & OSI_WATCH_FETCH) : (m->watch & OSI_WATCH_MEMR))
            m->bus_hook(m, m->bus_hook_user, OSI_BUS_MEMR, a, v);
    }
    return v;
}

static void bus_write(void *ctx, uint16_t a, uint8_t v)
{
    osi_machine_t *m = ctx;
    m->open_bus = v;
    if (m->card)
        osi_card_other_read(m->card);
    mem_write(m, a, v);
    if (m->bus_hook && !m->hooks_off && (m->watch & OSI_WATCH_MEMW))
        m->bus_hook(m, m->bus_hook_user, OSI_BUS_MEMW, a, v);
}

/* ---- the debugger's view ---- */

uint32_t osi_machine_space_size(const osi_machine_t *m, int space)
{
    (void)m;
    switch (space)
    {
    case OSI_PEEK_CPU: return 0x10000;
    case OSI_PEEK_VRAM: return OSI_VRAM_SIZE;
    case OSI_PEEK_COLOR: return OSI_VRAM_SIZE;
    case OSI_PEEK_CARD: return C1P_RAM_SIZE;
    default: return 0;
    }
}

uint8_t osi_machine_peek(osi_machine_t *m, int space, uint32_t addr)
{
    switch (space)
    {
    case OSI_PEEK_CPU:
    {
        uint16_t a = (uint16_t)addr;
        if (a == OSI_KBD_ADDR)
            return keyboard_read(m);
        return mem_read(m, a, true);
    }
    case OSI_PEEK_VRAM: return m->vram[addr & (OSI_VRAM_SIZE - 1)];
    case OSI_PEEK_COLOR: return m->cram[addr & (OSI_VRAM_SIZE - 1)];
    case OSI_PEEK_CARD: return m->card && addr < C1P_RAM_SIZE ? m->card->card.ram[addr] : 0xFF;
    default: return 0xFF;
    }
}

void osi_machine_poke(osi_machine_t *m, int space, uint32_t addr, uint8_t v)
{
    switch (space)
    {
    case OSI_PEEK_CPU:
    {
        uint16_t a = (uint16_t)addr;
        if (a < m->ram_size)
            m->ram[a] = v;
        else if (a >= OSI_VRAM_BASE && a < OSI_CRAM_BASE)
            m->vram[a - OSI_VRAM_BASE] = v;
        else if (a >= OSI_CRAM_BASE && a < OSI_CTRL_ADDR)
            m->cram[a - OSI_CRAM_BASE] = v & 0x0F;
        else if (m->card && a >= C1P_RAM_BASE && a < C1P_RAM_BASE + C1P_RAM_SIZE)
            m->card->card.ram[a - C1P_RAM_BASE] = v;
        else if (a == OSI_CTRL_ADDR && m->series2)
            m->d800 = v & 0x1F;
        break;
    }
    case OSI_PEEK_VRAM: m->vram[addr & (OSI_VRAM_SIZE - 1)] = v; break;
    case OSI_PEEK_COLOR: m->cram[addr & (OSI_VRAM_SIZE - 1)] = v & 0x0F; break;
    case OSI_PEEK_CARD:
        if (m->card && addr < C1P_RAM_SIZE)
            m->card->card.ram[addr] = v;
        break;
    default: break;
    }
}

void osi_machine_track(osi_machine_t *m, bool on)
{
    if (on && !m->vt)
        m->vt = calloc(1, sizeof *m->vt);
    else if (!on && m->vt)
    {
        free(m->vt);
        m->vt = NULL;
    }
    if (m->vt)
        for (int i = 0; i < 2 * OSI_VRAM_SIZE; i++)
            m->vt->cell[i].pc = -1;
}

int osi_machine_line(const osi_machine_t *m)
{
    uint64_t in = m->cpu.cycles - m->frame_start;
    int line = (int)(in / m->cycles_per_line);
    return line > OSI_LINES ? OSI_LINES : line;
}

/* ---- the visible area ---- */

void osi_machine_area_rect(int area, bool wide, int *x, int *y, int *w, int *h)
{
    switch (area)
    {
    case OSI_AREA_SB3:      /* 32 x 28 from $D080 */
        *x = 0; *y = 32; *w = 512; *h = 224;
        break;
    case OSI_AREA_FULL:
        *x = 0; *y = 0; *w = OSI_RASTER_W; *h = OSI_RASTER_H;
        break;
    default:                /* TV: 24 x 24 from $D085, 48 x 12 from $D08B */
        if (wide)
        {
            *x = 11 * 8; *y = 2 * 16;
        }
        else
        {
            *x = 5 * 16; *y = 4 * 8;
        }
        *w = 384;
        *h = 192;
        break;
    }
}

void osi_machine_snapshot(osi_machine_t *m, uint32_t *dst)
{
    int x, y, w, h;
    osi_machine_area_rect(m->area, m->series2 && (m->d800 & OSI_D800_64X16), &x, &y, &w, &h);
    for (int row = 0; row < h; row++)
        memcpy(&dst[row * w], &m->raster[(y + row) * OSI_RASTER_W + x], (size_t)w * 4);
}

/* ---- running ---- */

static void end_frame(osi_machine_t *m)
{
    if (m->line_done < OSI_LINES)
        osi_video_lines(m, m->line_done, OSI_LINES);
    osi_sound_frame_end(m);
    osi_machine_snapshot(m, m->fb);
    if (m->vt)
    {
        memcpy(m->vt->frame_vram, m->vram, OSI_VRAM_SIZE);
        memcpy(m->vt->frame_cram, m->cram, OSI_VRAM_SIZE);
        m->vt->frame_d800 = m->d800;
        memcpy(m->vt->heat_last, m->vt->heat, sizeof m->vt->heat);
        memset(m->vt->heat, 0, sizeof m->vt->heat);
        m->vt->writes_last = m->vt->writes_frame;
        m->vt->writes_frame = 0;
    }
    m->frames_done++;
    m->frame_start += m->cycles_per_frame;
    m->line_done = 0;
}

static void rebuild_matrix(osi_machine_t *m)
{
    memcpy(m->matrix, m->keys_live, sizeof m->matrix);
    m->matrix[0] &= (uint8_t)~0x01;
    if (m->tap_lock >= 0 ? m->tap_lock : m->shift_lock)
        m->matrix[0] |= 0x01;
}

void osi_machine_step(osi_machine_t *m)
{
    if (m->reset_live)
    {
        /* BREAK held: the CPU sits in reset, the rest of the machine runs */
        m->in_reset = true;
        m->cpu.cycles += 4;
    }
    else if (m->in_reset)
    {
        m->in_reset = false;
        m6502_reset(&m->cpu);
    }
    else
        m6502_step(&m->cpu);

    int line = osi_machine_line(m);
    if (line > m->line_done)
    {
        osi_video_lines(m, m->line_done, line);
        m->line_done = line;
    }
    if (m->card)
    {
        uint32_t now = card_now(m);
        if ((int32_t)(now - m->card->next_service) >= 0)
            osi_card_service(m->card, now);
    }
    if (m->acia.playing || m->acia.tx_busy)
        osi_acia_tick(m);
    if (m->cpu.cycles - m->frame_start >= m->cycles_per_frame)
        end_frame(m);
}

void osi_machine_run_frame(osi_machine_t *m)
{
    const uint64_t frame = m->frames_done;
    rebuild_matrix(m);
    m->stop_now = false;
    while (m->frames_done == frame)
    {
        if (m->instr_hook && !m->in_reset && !m->reset_live)
        {
            m->instr_hook(m, m->instr_hook_user);
            if (m->stop_now)
                return;
        }
        osi_machine_step(m);
    }
}

void osi_machine_reset(osi_machine_t *m)
{
    m->in_reset = false;
    m6502_reset(&m->cpu);
}

void osi_machine_init(osi_machine_t *m, const osi_machine_opts_t *o)
{
    osi_vtrack_t *vt = m->vt;
    memset(m, 0, sizeof *m);
    m->vt = vt;
    m->machine = o->machine;
    m->series2 = o->machine != OSI_MACHINE_C1P_SERIES1;
    m->cpu_hz = o->cpu_fast ? OSI_CPU_HZ_FAST : OSI_CPU_HZ_STOCK;
    m->cycles_per_frame = m->cpu_hz / 60;
    m->cycles_per_line = m->cycles_per_frame / OSI_LINES;
    m->ram_size = o->ram_kb == 4 ? 0x1000 : 0x2000;
    m->has630 = o->has630 && m->series2;
    m->series1_dac = o->series1_dac;
    m->area = o->area;
    m->phosphor = o->phosphor;
    m->shift_lock = o->shift_lock;
    m->tap_lock = -1;
    m->card = o->card;

    memcpy(m->rom_basic, osi_rom_basic1, 0x800);
    memcpy(m->rom_basic + 0x800, osi_rom_basic2, 0x800);
    memcpy(m->rom_basic + 0x1000, o->basic_fixed ? osi_rom_basic3_fixed : osi_rom_basic3, 0x800);
    memcpy(m->rom_basic + 0x1800, osi_rom_basic4, 0x800);
    memcpy(m->rom_mon, osi_rom_monitor, 0x800);

    /* power-on: the 2114s hold noise. A fixed pattern keeps runs repeatable. */
    uint32_t seed = 0x6502C1Fu;
    for (int i = 0; i < OSI_VRAM_SIZE; i++)
    {
        seed = seed * 1103515245u + 12345u;
        m->vram[i] = (uint8_t)(seed >> 16);
        m->cram[i] = (uint8_t)(seed >> 24) & 0x0F;
    }

    int x, y;
    osi_machine_area_rect(m->area, false, &x, &y, &m->fb_w, &m->fb_h);
    osi_video_init(m);

    m6502_init(&m->cpu, m, bus_read, bus_write);
    osi_acia_reset(&m->acia);
    m->kbd_latch = 0xFF;
    osi_sound_init(m);
    m6502_reset(&m->cpu);
    m->frame_start = 0;
    osi_sound_init(m);
    m->snd_cycle = 0;
}
