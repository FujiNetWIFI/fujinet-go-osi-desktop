/*
 * osi_internal.h -- the emulated Ohio Scientific Challenger 1P, shared by the
 * core modules, the host and the debugger engine.
 *
 * The machine is the Model 600 board (the Superboard II inside the C1P case)
 * with the FujiNet card on J1 where a Model 610 would go, and optionally the
 * Model 630 colour/I/O expander. Its documentation:
 *
 *   MAME src/mame/osi/osi.cpp, osi_v.cpp (BSD-3-Clause, Curt Coder, Robbbert,
 *     Wilbert Pol): the memory map, the keyboard matrix, the $D800 register,
 *     the video raster, the 630 tone generator, the ROM set -- a reference,
 *     not copied code
 *   osiemu (BSD-2-Clause, Ivo van Poorten): the 630's colour output stage and
 *     the 600's 8-bit DAC resistor network (doc/reveng/osi630.txt,
 *     600-DAC-color-n32-bk.txt), the typing table and the joystick wiring --
 *     ported with that licence's notice kept (COMPLIANCE.md)
 *   the SAMS C1P service manual's 600 schematic
 *
 * Time is the CPU's clock. The 600 board divides its 3.93216 MHz crystal (X1)
 * by 4 for the 6502 (0.98304 MHz; the common speed-up divides by 2) and by
 * 65536 for the frame: exactly 60 Hz, 256 lines, the character generator
 * scanned the whole time, blanking and sync included -- which is why a TV
 * shows only the middle of the screen memory (24 x 24 of 32 x 32, 48 x 12 of
 * 64 x 16). The raster here is the whole 512 x 256 the counters scan.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OSI_INTERNAL_H
#define OSI_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "osisession.h"     /* OSI_MACHINE_*, OSI_AREA_*, ... */
#include "m6502.h"
#include "fujinet_card.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- the clocks ---- */
#define OSI_X1_HZ          3932160u
#define OSI_CPU_HZ_STOCK   (OSI_X1_HZ / 4)       /* 983040 */
#define OSI_CPU_HZ_FAST    (OSI_X1_HZ / 2)       /* 1966080 */
#define OSI_FRAME_HZ       60.0                  /* X1 / 65536 */
#define OSI_LINES          256                   /* every one scanned from VRAM */

/* ---- the raster: 64 character cells of 8 dots by 256 lines; 32 x 32 mode
 * doubles each dot ---- */
#define OSI_RASTER_W       512
#define OSI_RASTER_H       256
#define OSI_FB_MAX_W       OSI_RASTER_W
#define OSI_FB_MAX_H       OSI_RASTER_H

/* ---- memory ---- */
#define OSI_VRAM_BASE      0xD000
#define OSI_CRAM_BASE      0xD400
#define OSI_VRAM_SIZE      0x400
#define OSI_CTRL_ADDR      0xD800
#define OSI_KBD_ADDR       0xDF00
#define OSI_ACIA_ADDR      0xF000
#define OSI_TONE_ADDR      0xF7C0   /* 630: the tone generator's divisor */
#define OSI_630CTL_ADDR    0xF7E0   /* 630: AC control, tone enable, modem select */

/* $D800, write-only (the LS174 at U72) */
#define OSI_D800_64X16     0x01     /* /32: 64 x 16 instead of 32 x 32 */
#define OSI_D800_COLOR     0x02     /* the 630's colour enable */
#define OSI_D800_BK0       0x04     /* ROM bank selects: wired to nothing on a stock C1P */
#define OSI_D800_BK1       0x08
#define OSI_D800_DAC       0x10     /* the DAC on $DF00 enabled */

/* $F7E0 on the 630 */
#define OSI_630_AC         0x01     /* AC control enable */
#define OSI_630_TONE       0x02     /* tone generator on */
#define OSI_630_MODEM      0x04     /* modem select (0 printer, 1 modem) */

/* ---- sound ---- */
#define OSI_AUDIO_RATE     OSISESSION_AUDIO_RATE
#define OSI_AUDIO_MAX      2048     /* stereo frames buffered per run_frame */

/* ---- the debugger's spaces (osidebug.h's numbering) ---- */
#define OSI_PEEK_CPU       0        /* the 64K as the CPU would read it, no side effects */
#define OSI_PEEK_VRAM      1        /* the 1K screen memory */
#define OSI_PEEK_COLOR     2        /* the 630's 1K colour memory (4 bits a cell) */
#define OSI_PEEK_CARD      3        /* the card's 24K RAM, enabled or not */

/* ---- hooks ---- */
#define OSI_WATCH_MEMR     0x01     /* data reads (not opcode fetches) */
#define OSI_WATCH_MEMW     0x02     /* writes */
#define OSI_WATCH_FETCH    0x04     /* opcode fetches */

#define OSI_BUS_MEMR       1
#define OSI_BUS_MEMW       2

/* ---- the 6850 on the cassette port ---- */
typedef struct {
    uint8_t cr;               /* the control register */
    uint8_t sr;               /* status: RDRF TDRE DCD CTS FE OVRN PE IRQ */
    uint8_t rdr, tdr;
    bool tx_busy;
    uint64_t tx_done;         /* the cycle the byte in the shifter is out */
    uint64_t rx_next;         /* the cycle the next tape byte lands */
    /* the tape */
    uint8_t *play;            /* the byte stream being played (owned), or NULL */
    uint32_t play_len, play_pos;
    bool playing, recording;
    uint8_t *rec;
    uint32_t rec_len, rec_cap;
} osi_acia_t;

/* ---- the debugger's video bookkeeping (allocated while a debugger is
 * attached: osi_machine_track) ---- */
typedef struct {
    uint64_t cycle;
    uint32_t frame;
    int16_t line;
    uint16_t pc;
    uint16_t addr;            /* $D000-$D7FF */
    uint8_t value, old;
} osi_vwrite_t;

#define OSI_VWRITE_RING 16384

typedef struct {
    osi_vwrite_t ring[OSI_VWRITE_RING];
    uint64_t total;
    struct {
        uint64_t cycle;
        uint32_t frame;
        uint32_t writes;
        int32_t pc;
        int16_t line;
        uint8_t old;
    } cell[2 * OSI_VRAM_SIZE];          /* screen then colour */
    uint8_t heat[2 * OSI_VRAM_SIZE];
    uint8_t heat_last[2 * OSI_VRAM_SIZE];
    uint8_t frame_vram[OSI_VRAM_SIZE];  /* at the last frame's end */
    uint8_t frame_cram[OSI_VRAM_SIZE];
    uint8_t frame_d800;
    uint32_t writes_frame, writes_last;
} osi_vtrack_t;

typedef struct osi_mach osi_machine_t;

typedef struct {
    int machine;              /* OSI_MACHINE_* */
    int ram_kb;               /* on-board RAM: 4 or 8 */
    bool cpu_fast;            /* 1.966 MHz */
    bool basic_fixed;         /* basic3.rom at $B000 */
    bool has630;
    bool series1_dac;         /* the Series I's 4-bit DAC heard */
    int area;                 /* OSI_AREA_* */
    int phosphor;             /* OSI_PHOSPHOR_* */
    bool shift_lock;          /* the SHIFT LOCK key latched down at power-on */
    osi_card_t *card;         /* NULL: nothing on J1 */
} osi_machine_opts_t;

struct osi_mach {
    m6502_t cpu;
    int machine;
    bool series2;             /* the 600 rev D: $D800, 64 x 16, the 630 */
    uint32_t cpu_hz;
    uint32_t cycles_per_frame;
    uint32_t cycles_per_line;

    /* the frame */
    uint64_t frame_start;     /* cycle the frame began */
    uint64_t frames_done;
    int line_done;            /* raster lines drawn this frame */

    /* memory */
    uint8_t ram[0x2000];
    uint32_t ram_size;
    uint8_t vram[OSI_VRAM_SIZE];
    uint8_t cram[OSI_VRAM_SIZE];
    bool has630;
    bool series1_dac;
    uint8_t rom_basic[0x2000];
    uint8_t rom_mon[0x800];
    uint8_t d800;
    uint8_t open_bus;         /* the last byte on the data bus */

    /* the keyboard: kbd_latch is the row select (and the DAC's input);
     * matrix bits are 1 = pressed, the board reads them active low */
    uint8_t kbd_latch;
    uint32_t kbd_reads;       /* reads of $DF00 (the typing queue waits for the program to look) */
    uint8_t matrix[8];        /* what the CPU sees, rebuilt from the sources */
    uint8_t keys_live[8];     /* set by the host between instructions */
    bool shift_lock;          /* the latching key, down */
    int8_t tap_lock;          /* a typed tap's SHIFT LOCK (0/1) while it is down, else -1 */
    bool reset_live;          /* BREAK held: the CPU sits in reset */
    bool in_reset;

    /* the 630 */
    uint8_t tone_div;         /* $F7C0 */
    uint8_t ctl630;           /* $F7E0 */

    /* sound: the DAC and the tone, integrated per output sample */
    uint64_t snd_cycle;       /* the cycle the integration reached */
    double snd_pos;           /* output samples, fractional, since frame start */
    double snd_acc;           /* level x cycles in the current sample */
    double snd_acc_cycles;
    double tone_phase;
    float snd_level;          /* the DAC's level now */
    float dc_x, dc_y;         /* the DC blocker's state */
    float out[OSI_AUDIO_MAX * 2];
    int out_frames;
    float dac_table[256];

    /* the cassette */
    osi_acia_t acia;

    /* video: the raster, and the visible area cut from it */
    uint32_t raster[OSI_RASTER_W * OSI_RASTER_H];
    uint32_t fb[OSI_FB_MAX_W * OSI_FB_MAX_H];
    int area;
    int fb_w, fb_h;
    int phosphor;
    uint32_t palette[2][8];   /* the 630: [background|foreground][RGB] */
    uint32_t mono_fg;

    /* the card */
    osi_card_t *card;

    /* debugger */
    void (*instr_hook)(osi_machine_t *m, void *user);
    void *instr_hook_user;
    void (*bus_hook)(osi_machine_t *m, void *user, int kind, uint16_t addr, uint8_t data);
    void *bus_hook_user;
    uint8_t watch;
    bool hooks_off;           /* peeks and the debugger's own reads */
    osi_vtrack_t *vt;
    uint64_t frame_stop;      /* run_frame stops when frames_done reaches it (0 off) */
    bool stop_now;            /* the hook asked run_frame to return at once */
};

/* ---- machine.c ---- */
void osi_machine_init(osi_machine_t *m, const osi_machine_opts_t *o);
/* Runs to the end of the frame (or until stop_now). */
void osi_machine_run_frame(osi_machine_t *m);
/* One instruction (the debugger's step), with the frame bookkeeping. */
void osi_machine_step(osi_machine_t *m);
/* BREAK: the CPU's reset (held while down). */
void osi_machine_reset(osi_machine_t *m);
uint8_t osi_machine_peek(osi_machine_t *m, int space, uint32_t addr);
void osi_machine_poke(osi_machine_t *m, int space, uint32_t addr, uint8_t v);
uint32_t osi_machine_space_size(const osi_machine_t *m, int space);
/* The visible area, cut from the raster, into m->fb (fb_w x fb_h). */
void osi_machine_snapshot(osi_machine_t *m, uint32_t *dst);
void osi_machine_track(osi_machine_t *m, bool on);
/* The beam: the raster line (0-255) the CPU's clock is on. */
int  osi_machine_line(const osi_machine_t *m);
uint32_t osi_machine_card_now(const osi_machine_t *m);
/* The rectangle of the raster `area` shows in the current mode. */
void osi_machine_area_rect(int area, bool wide, int *x, int *y, int *w, int *h);

/* ---- video.c ---- */
void osi_video_init(osi_machine_t *m);
/* Draws raster lines [from, to) from the screen memory as it is now. */
void osi_video_lines(osi_machine_t *m, int from, int to);
/* The 630's colours (osiemu's output-stage model). */
void osi_video_palette_630(uint32_t pal[2][8]);
uint32_t osi_video_phosphor(int phosphor);

/* ---- sound.c ---- */
void osi_sound_init(osi_machine_t *m);
/* Integrates the outputs up to `cycle` (call before a level changes and at
 * the frame's end). */
void osi_sound_advance(osi_machine_t *m, uint64_t cycle);
void osi_sound_dac_write(osi_machine_t *m, uint8_t v);
void osi_sound_frame_end(osi_machine_t *m);

/* ---- acia.c ---- */
void osi_acia_reset(osi_acia_t *a);
uint8_t osi_acia_read(osi_machine_t *m, int reg, bool peek);
void osi_acia_write(osi_machine_t *m, int reg, uint8_t v);
void osi_acia_tick(osi_machine_t *m);
/* The cassette: play a byte stream (copied), record, stop. */
void osi_acia_play(osi_acia_t *a, const uint8_t *data, uint32_t len);
void osi_acia_record(osi_acia_t *a);
void osi_acia_stop(osi_acia_t *a);

#ifdef __cplusplus
}
#endif

#endif /* OSI_INTERNAL_H */
