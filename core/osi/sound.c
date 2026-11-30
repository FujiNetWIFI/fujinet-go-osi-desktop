/*
 * sound.c -- the 600's DAC and the 630's tone generator, at 48 kHz.
 *
 * The DAC: on the 600 rev D (the Series II) every write to $DF00 -- the
 * keyboard's row select -- also drives an 8-bit resistor DAC, while $D800 bit
 * 4 enables it (which is why it can be turned off: the keyboard scan would
 * otherwise buzz). Its resistors are the 542B's (68K 33K 16K 8.2K 3.9K 2K 1K
 * 510 into 510), so its levels are not quite linear. The Series I board's
 * 4-bit ladder on bits 2-5 has no enable; the "series1_dac" setting turns it
 * on (MAME's sb2m600b leaves it off by default too).
 *
 *   The DAC's level table is ported from osiemu's src/sound.c,
 *   calculate_542b_dac_volumes() (Copyright (c) 2024 Ivo van Poorten,
 *   BSD-2-Clause; see COMPLIANCE.md).
 *
 * The 630's tone: $F7C0 holds a divisor N, the tone is 49152 / N Hz, a square
 * wave, on while $F7E0 bit 1 is set (MAME's osi.cpp).
 *
 * The DAC's level is integrated over each output sample (a box filter), so a
 * program toggling it faster than 48 kHz is heard as its average, not as
 * aliasing. A DC blocker keeps the unipolar DAC centred.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "osi_internal.h"

#include <string.h>

#define DAC_GAIN  0.45f
#define TONE_GAIN 0.25f

static void dac_table(float *t)
{
    static const double r_bits[8] = {68000, 33000, 16000, 8200, 3900, 2000, 1000, 510};
    const double r_top = 510, norm_zero = 1.659589;
    for (int x = 0; x < 256; x++)
    {
        double g = 0.0;
        for (int bit = 0; bit < 8; bit++)
            if (!(x & (1 << bit)))
                g += 1.0 / r_bits[bit];
        double r_bottom = g == 0.0 ? 1e9 : 1.0 / g;
        double vout = 5.0 * r_bottom / (r_top + r_bottom);
        t[x] = (float)((vout - norm_zero) / (5.0 - norm_zero));
    }
}

void osi_sound_init(osi_machine_t *m)
{
    dac_table(m->dac_table);
    m->snd_cycle = m->cpu.cycles;
    m->snd_pos = 0.0;
    m->snd_acc = 0.0;
    m->snd_acc_cycles = 0.0;
    m->tone_phase = 0.0;
    m->snd_level = 0.0f;
    m->dc_x = m->dc_y = 0.0f;
    m->out_frames = 0;
}

static float tone_level(osi_machine_t *m)
{
    if (!m->has630 || !(m->ctl630 & OSI_630_TONE) || m->tone_div == 0)
        return 0.0f;
    const double hz = 49152.0 / m->tone_div;
    if (hz >= OSI_AUDIO_RATE / 2)
        return 0.0f;
    m->tone_phase += hz / OSI_AUDIO_RATE;
    m->tone_phase -= (int)m->tone_phase;
    return m->tone_phase < 0.5 ? TONE_GAIN : -TONE_GAIN;
}

static void emit(osi_machine_t *m, float dac)
{
    if (m->out_frames >= OSI_AUDIO_MAX)
        return;
    /* the DC blocker: y = x - x' + 0.995 y' */
    float x = dac * DAC_GAIN;
    float y = x - m->dc_x + 0.995f * m->dc_y;
    m->dc_x = x;
    m->dc_y = y;
    float v = y + tone_level(m);
    if (v > 1.0f)
        v = 1.0f;
    else if (v < -1.0f)
        v = -1.0f;
    m->out[m->out_frames * 2] = v;
    m->out[m->out_frames * 2 + 1] = v;
    m->out_frames++;
}

void osi_sound_advance(osi_machine_t *m, uint64_t cycle)
{
    const double cps = (double)m->cpu_hz / OSI_AUDIO_RATE;
    if (cycle <= m->snd_cycle)
        return;
    double span = (double)(cycle - m->snd_cycle);
    m->snd_cycle = cycle;
    while (span > 0.0)
    {
        double room = cps - m->snd_acc_cycles;
        double take = span < room ? span : room;
        m->snd_acc += m->snd_level * take;
        m->snd_acc_cycles += take;
        span -= take;
        if (m->snd_acc_cycles >= cps - 1e-9)
        {
            emit(m, (float)(m->snd_acc / cps));
            m->snd_acc = 0.0;
            m->snd_acc_cycles = 0.0;
        }
    }
}

void osi_sound_dac_write(osi_machine_t *m, uint8_t v)
{
    float level;
    if (m->series2)
        level = (m->d800 & OSI_D800_DAC) ? m->dac_table[v] : 0.0f;
    else
        level = m->series1_dac ? ((v >> 2) & 0x0F) / 15.0f : 0.0f;
    if (level == m->snd_level)
        return;
    osi_sound_advance(m, m->cpu.cycles);
    m->snd_level = level;
}

void osi_sound_frame_end(osi_machine_t *m)
{
    osi_sound_advance(m, m->cpu.cycles);
}
