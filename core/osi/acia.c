/*
 * acia.c -- the 600 board's MC6850 at $F000, wired to the cassette port.
 *
 * The board clocks it at 4800 Hz (X1 / 819.2, MAME's osi.cpp), so with the
 * divide-by-16 the monitor and BASIC select it runs at 300 baud. The tape is
 * a byte stream rather than Kansas City tones: Play feeds a file's bytes to
 * the receiver one character time apart, Record keeps what the transmitter
 * sends. The modem-control inputs are tied active on the 600 (DCD and CTS low).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "osi_internal.h"

#include <stdlib.h>
#include <string.h>

#define SR_RDRF 0x01
#define SR_TDRE 0x02
#define SR_DCD  0x04
#define SR_CTS  0x08
#define SR_FE   0x10
#define SR_OVRN 0x20
#define SR_PE   0x40
#define SR_IRQ  0x80

#define ACIA_CLOCK_HZ 4800u

void osi_acia_reset(osi_acia_t *a)
{
    a->cr = 0x03;
    a->sr = SR_TDRE;
    a->tx_busy = false;
}

/* Cycles per character at the selected divider and word. */
static uint64_t char_cycles(const osi_machine_t *m)
{
    static const int bits[8] = {11, 11, 10, 10, 11, 10, 11, 11};   /* start + data + parity + stop */
    unsigned div;
    switch (m->acia.cr & 3)
    {
    case 0: div = 1; break;
    case 1: div = 16; break;
    default: div = 64; break;
    }
    return (uint64_t)bits[(m->acia.cr >> 2) & 7] * div * m->cpu_hz / ACIA_CLOCK_HZ;
}

static void irq_update(osi_machine_t *m)
{
    osi_acia_t *a = &m->acia;
    bool irq = ((a->cr & 0x80) && (a->sr & (SR_RDRF | SR_OVRN))) ||
               (((a->cr >> 5) & 3) == 1 && (a->sr & SR_TDRE));
    a->sr = irq ? (uint8_t)(a->sr | SR_IRQ) : (uint8_t)(a->sr & ~SR_IRQ);
    /* the 600 does not wire the ACIA's IRQ to the CPU */
}

uint8_t osi_acia_read(osi_machine_t *m, int reg, bool peek)
{
    osi_acia_t *a = &m->acia;
    if (!(reg & 1))
        return a->sr;
    uint8_t v = a->rdr;
    if (!peek)
    {
        a->sr &= (uint8_t)~(SR_RDRF | SR_OVRN);
        irq_update(m);
    }
    return v;
}

static void rec_put(osi_acia_t *a, uint8_t v)
{
    if (!a->recording)
        return;
    if (a->rec_len == a->rec_cap)
    {
        uint32_t cap = a->rec_cap ? a->rec_cap * 2 : 4096;
        uint8_t *p = realloc(a->rec, cap);
        if (!p)
            return;
        a->rec = p;
        a->rec_cap = cap;
    }
    a->rec[a->rec_len++] = v;
}

void osi_acia_write(osi_machine_t *m, int reg, uint8_t v)
{
    osi_acia_t *a = &m->acia;
    if (!(reg & 1))
    {
        if ((v & 3) == 3)
        {
            /* master reset */
            a->sr = SR_TDRE;
            a->tx_busy = false;
        }
        a->cr = v;
        /* the receiver starts over at the new rate */
        if (a->playing)
            a->rx_next = m->cpu.cycles + char_cycles(m);
        irq_update(m);
        return;
    }
    a->tdr = v;
    rec_put(a, v);
    a->sr &= (uint8_t)~SR_TDRE;
    a->tx_busy = true;
    a->tx_done = m->cpu.cycles + char_cycles(m);
    irq_update(m);
}

void osi_acia_tick(osi_machine_t *m)
{
    osi_acia_t *a = &m->acia;
    if (a->tx_busy && m->cpu.cycles >= a->tx_done)
    {
        a->tx_busy = false;
        a->sr |= SR_TDRE;
        irq_update(m);
    }
    if (a->playing && (a->cr & 3) != 3 && m->cpu.cycles >= a->rx_next)
    {
        if (a->play_pos >= a->play_len)
        {
            a->playing = false;
            return;
        }
        if (a->sr & SR_RDRF)
            a->sr |= SR_OVRN;
        a->rdr = a->play[a->play_pos++];
        a->sr |= SR_RDRF;
        a->rx_next = m->cpu.cycles + char_cycles(m);
        irq_update(m);
    }
}

void osi_acia_play(osi_acia_t *a, const uint8_t *data, uint32_t len)
{
    free(a->play);
    a->play = NULL;
    a->play_len = a->play_pos = 0;
    a->playing = false;
    if (!data || !len)
        return;
    uint8_t *copy = malloc(len);
    if (!copy)
        return;
    memcpy(copy, data, len);
    a->play = copy;
    a->play_len = len;
    a->rx_next = 0;
    a->playing = true;
}

void osi_acia_record(osi_acia_t *a)
{
    a->rec_len = 0;
    a->recording = true;
}

void osi_acia_stop(osi_acia_t *a)
{
    a->playing = false;
    a->recording = false;
}
