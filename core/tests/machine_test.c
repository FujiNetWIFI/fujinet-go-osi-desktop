/*
 * machine_test -- the Challenger 1P from power-on, no session, no card.
 *
 *   - the ROM's D/C/W/M? lands in the TV's 24 x 24 window ($D085 + 22 rows)
 *   - C cold-starts BASIC: both $B000 ROMs, 8K and 4K of RAM
 *   - the keyboard matrix reads active low on the selected rows
 *   - $D800: 64 x 16 mode and its TV window; the 630's colour memory (4 bits,
 *     open bus above; absent without a 630) and its decode
 *   - the 630's tone and the DAC make sound; the cassette ACIA plays bytes
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "osi_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_fail;
#define CHECK(c, ...)                                     \
    do                                                    \
    {                                                     \
        if (!(c))                                         \
        {                                                 \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);   \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
            s_fail++;                                     \
        }                                                 \
    } while (0)

static osi_machine_t s_m;

static void frames(int n)
{
    for (int i = 0; i < n; i++)
    {
        osi_machine_run_frame(&s_m);
        s_m.out_frames = 0;
    }
}

static void tap(int row, int col)
{
    s_m.keys_live[row] |= (uint8_t)(1 << col);
    frames(3);
    s_m.keys_live[row] &= (uint8_t)~(1 << col);
    frames(3);
}

/* The 32-column screen row as text. */
static void row_text(int row, char *out)
{
    for (int c = 0; c < 32; c++)
    {
        uint8_t v = s_m.vram[row * 32 + c];
        out[c] = (v >= 0x20 && v < 0x7F) ? (char)v : '.';
    }
    out[32] = 0;
}

static bool screen_has(const char *s)
{
    char line[33];
    for (int r = 0; r < 32; r++)
    {
        row_text(r, line);
        if (strstr(line, s))
            return true;
    }
    return false;
}

static void power_on(int machine, int ram_kb, bool fixed, bool has630)
{
    osi_machine_opts_t o = {0};
    o.machine = machine;
    o.ram_kb = ram_kb;
    o.basic_fixed = fixed;
    o.has630 = has630;
    o.area = OSI_AREA_TV;
    o.shift_lock = true;
    osi_machine_init(&s_m, &o);
}

static int bytes_free(void)
{
    char line[33];
    for (int r = 0; r < 32; r++)
    {
        row_text(r, line);
        char *p = strstr(line, "BYTES FREE");
        if (p)
            return atoi(line + 5);
    }
    return -1;
}

static void basic_cold(void)
{
    tap(2, 6);      /* C */
    frames(20);
    tap(5, 3);      /* RETURN: MEMORY SIZE? */
    frames(20);
    tap(5, 3);      /* RETURN: TERMINAL WIDTH? */
    frames(120);
}

static void test_boot(void)
{
    power_on(OSI_MACHINE_C1P_SERIES2, 8, false, true);
    frames(60);
    char line[33];
    row_text(27, line);
    CHECK(!memcmp(line + 5, "D/C/W/M ?", 9), "row 27 is \"%s\"", line);

    basic_cold();
    CHECK(screen_has("OSI 6502 BASIC"), "no BASIC banner");
    CHECK(bytes_free() == 7423, "8K: %d bytes free", bytes_free());
    CHECK(screen_has("OK"), "no OK");

    power_on(OSI_MACHINE_C1P_SERIES2, 4, true, true);
    frames(60);
    basic_cold();
    CHECK(screen_has("OSI 6502 BASIC"), "fixed ROM: no BASIC banner");
    CHECK(bytes_free() > 3000 && bytes_free() < 4096, "4K: %d bytes free", bytes_free());

    power_on(OSI_MACHINE_C1P_SERIES1, 8, false, false);
    frames(60);
    CHECK(screen_has("D/C/W/M ?"), "Series I: no prompt");
}

static void test_keyboard(void)
{
    power_on(OSI_MACHINE_C1P_SERIES2, 8, false, false);
    s_m.shift_lock = false;
    memset(s_m.keys_live, 0, 8);
    s_m.keys_live[2] = 0x40;            /* C */
    memcpy(s_m.matrix, s_m.keys_live, 8);
    s_m.kbd_latch = 0xFF;
    CHECK(osi_machine_peek(&s_m, OSI_PEEK_CPU, 0xDF00) == 0xFF, "no row selected");
    s_m.kbd_latch = (uint8_t)~0x04;     /* row 2 */
    CHECK(osi_machine_peek(&s_m, OSI_PEEK_CPU, 0xDF00) == (uint8_t)~0x40, "row 2 reads %02X",
          osi_machine_peek(&s_m, OSI_PEEK_CPU, 0xDF00));
    s_m.kbd_latch = (uint8_t)~0x08;     /* row 3 */
    CHECK(osi_machine_peek(&s_m, OSI_PEEK_CPU, 0xDF00) == 0xFF, "row 3 reads %02X",
          osi_machine_peek(&s_m, OSI_PEEK_CPU, 0xDF00));
}

/* Runs a little program at $0200 until it loops on itself. */
static void run_at(const uint8_t *code, int len, int max_frames)
{
    memcpy(&s_m.ram[0x200], code, (size_t)len);
    s_m.cpu.pc = 0x200;
    const uint64_t until = s_m.frames_done + (uint64_t)max_frames;
    while (s_m.frames_done < until)
    {
        uint16_t before = s_m.cpu.pc;
        osi_machine_step(&s_m);
        if (s_m.cpu.pc == before && s_m.cpu.opcode == 0x4C)
            break;
    }
}

static void test_video(void)
{
    power_on(OSI_MACHINE_C1P_SERIES2, 8, false, true);
    int x, y, w, h;
    osi_machine_area_rect(OSI_AREA_TV, false, &x, &y, &w, &h);
    CHECK(x == 80 && y == 32 && w == 384 && h == 192, "TV 32x32 %d,%d %dx%d", x, y, w, h);
    osi_machine_area_rect(OSI_AREA_TV, true, &x, &y, &w, &h);
    CHECK(x == 88 && y == 32 && w == 384 && h == 192, "TV 64x16 %d,%d %dx%d", x, y, w, h);
    CHECK(s_m.fb_w == 384 && s_m.fb_h == 192, "fb %dx%d", s_m.fb_w, s_m.fb_h);

    /* $D800 from a program: 64 x 16 and colour on, a colour cell probed */
    static const uint8_t prog[] = {
        0xA9, 0x03, 0x8D, 0x00, 0xD8,   /* LDA #3 / STA $D800 */
        0xA9, 0x05, 0x8D, 0x00, 0xD4,   /* LDA #5 / STA $D400 */
        0xAD, 0x00, 0xD4, 0x85, 0x10,   /* LDA $D400 / STA $10 */
        0x4C, 0x0F, 0x02,               /* JMP * */
    };
    run_at(prog, sizeof prog, 5);
    CHECK(s_m.d800 == 3, "d800 %02X", s_m.d800);
    CHECK((s_m.ram[0x10] & 0x0F) == 5, "colour RAM read back %02X", s_m.ram[0x10]);
    CHECK((s_m.ram[0x10] & 0xF0) == 0xD0, "colour RAM's top nibble is the bus's ($D4's D): %02X",
          s_m.ram[0x10]);

    /* the decode: a solid cell in white-on-dim (7, not inverted) and inverted */
    uint32_t pal[2][8];
    osi_video_palette_630(pal);
    CHECK(pal[1][7] == 0xFFFFFF || (pal[1][7] & 0xFF) > 0xC0, "white fg %06X", pal[1][7]);
    CHECK(pal[0][0] == pal[0][0] && (pal[0][0] & 0xFF) < 0x40, "colour 0 bg %06X", pal[0][0]);
    CHECK((pal[1][1] >> 16) > 0xC0 && (pal[1][1] & 0xFFFF) < 0x4040, "red fg %06X", pal[1][1]);
    memset(s_m.vram, ' ', sizeof s_m.vram);
    s_m.vram[0] = 0xA1;                  /* the block glyph */
    s_m.cram[0] = 0x02;                  /* red, not inverted */
    s_m.cram[1] = 0x03;                  /* red, inverted */
    osi_video_lines(&s_m, 0, 16);
    CHECK(s_m.raster[0 * OSI_RASTER_W + 3] == pal[1][1], "block pixel %06X want %06X",
          s_m.raster[3], pal[1][1]);
    CHECK(s_m.raster[0 * OSI_RASTER_W + 8 + 3] == pal[1][1], "space inverted %06X want %06X",
          s_m.raster[8 + 3], pal[1][1]);

    /* no 630: the colour memory is not there */
    power_on(OSI_MACHINE_C1P_SERIES2, 8, false, false);
    run_at(prog, sizeof prog, 5);
    CHECK(s_m.ram[0x10] == 0xD4, "no 630: $D400 read %02X (the bus's $D4)", s_m.ram[0x10]);
}

static float energy(void)
{
    double e = 0;
    for (int i = 0; i < s_m.out_frames; i++)
        e += s_m.out[i * 2] * s_m.out[i * 2];
    return (float)e;
}

static void test_sound(void)
{
    power_on(OSI_MACHINE_C1P_SERIES2, 8, false, true);
    static const uint8_t tone[] = {
        0xA9, 0x64, 0x8D, 0xC0, 0xF7,   /* LDA #100 / STA $F7C0: 491.5 Hz */
        0xA9, 0x02, 0x8D, 0xE0, 0xF7,   /* LDA #2 / STA $F7E0: on */
        0x4C, 0x0A, 0x02,
    };
    run_at(tone, sizeof tone, 2);
    s_m.out_frames = 0;
    osi_machine_run_frame(&s_m);
    CHECK(s_m.out_frames == 800, "%d samples a frame", s_m.out_frames);
    CHECK(energy() > 10.0f, "the 630's tone is silent (%f)", energy());
    int flips = 0;
    for (int i = 1; i < s_m.out_frames; i++)
        flips += (s_m.out[i * 2] > 0) != (s_m.out[i * 2 - 2] > 0);
    CHECK(flips > 10 && flips < 20, "%d zero crossings in 1/60 s of 491.5 Hz", flips);

    /* the DAC: on via $D800 bit 4, a square wave on $DF00 */
    power_on(OSI_MACHINE_C1P_SERIES2, 8, false, false);
    static const uint8_t dac[] = {
        0xA9, 0x10, 0x8D, 0x00, 0xD8,   /* DAC on */
        0xA9, 0x00, 0x8D, 0x00, 0xDF,   /* $0205: LDA #0 / STA $DF00 */
        0xA2, 0x40, 0xCA, 0xD0, 0xFD,   /* LDX #$40 / DEX / BNE */
        0xA9, 0xFF, 0x8D, 0x00, 0xDF,   /* LDA #$FF / STA $DF00 */
        0xA2, 0x40, 0xCA, 0xD0, 0xFD,
        0x4C, 0x05, 0x02,               /* JMP $0205 */
    };
    memcpy(&s_m.ram[0x200], dac, sizeof dac);
    s_m.cpu.pc = 0x200;
    frames(2);
    s_m.out_frames = 0;
    osi_machine_run_frame(&s_m);
    CHECK(energy() > 1.0f, "the DAC is silent (%f)", energy());

    /* and off: nothing */
    power_on(OSI_MACHINE_C1P_SERIES2, 8, false, false);
    memcpy(&s_m.ram[0x200], dac, sizeof dac);
    s_m.ram[0x201] = 0x00;              /* $D800 = 0 */
    s_m.cpu.pc = 0x200;
    frames(2);
    s_m.out_frames = 0;
    osi_machine_run_frame(&s_m);
    CHECK(energy() < 0.001f, "the DAC sounds while disabled (%f)", energy());
}

static void test_cassette(void)
{
    power_on(OSI_MACHINE_C1P_SERIES2, 8, false, false);
    static const uint8_t prog[] = {
        0xA9, 0x03, 0x8D, 0x00, 0xF0,   /* master reset */
        0xA9, 0x11, 0x8D, 0x00, 0xF0,   /* /16, 8N2: 300 baud */
        0xA0, 0x00,                     /* LDY #0 */
        0xAD, 0x00, 0xF0,               /* $020C: LDA $F000 */
        0x4A, 0x90, 0xFA,               /* LSR / BCC $020C */
        0xAD, 0x01, 0xF0,               /* LDA $F001 */
        0x99, 0x00, 0x03,               /* STA $0300,Y */
        0xC8, 0xC0, 0x03, 0xD0, 0xEF,   /* INY / CPY #3 / BNE $020C */
        0x4C, 0x1D, 0x02,               /* JMP * */
    };
    static const uint8_t tape[] = {'O', 'S', 'I'};
    osi_acia_play(&s_m.acia, tape, sizeof tape);
    memcpy(&s_m.ram[0x200], prog, sizeof prog);
    s_m.cpu.pc = 0x200;
    frames(12);                         /* 3 bytes at 300 baud: 110 ms */
    CHECK(!memcmp(&s_m.ram[0x300], "OSI", 3), "cassette read %02X %02X %02X", s_m.ram[0x300],
          s_m.ram[0x301], s_m.ram[0x302]);
}

int main(void)
{
    test_boot();
    test_keyboard();
    test_video();
    test_sound();
    test_cassette();
    if (s_fail)
    {
        printf("machine_test: %d failure(s)\n", s_fail);
        return 1;
    }
    printf("machine_test: OK\n");
    return 0;
}
