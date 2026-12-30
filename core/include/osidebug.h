/*
 * osidebug -- the debugger contract: a 6502 / Challenger 1P debugger engine
 * over the core (core/debugger/) behind a C API the four native debugger
 * windows share. The same shape as the Channel F, Studio II and Arcadia
 * siblings' debug headers, so the windows carry over; this is that engine with
 * the NMOS 6502, the C1P's screen and colour memory, its keyboard, $D800, the
 * Model 630, the cassette ACIA, and the FujiNet card (its RAM, the 610's
 * floppy, the pipe) on J1.
 *
 * Frontends consume ONLY this header (and osisession.h, which it includes):
 * everything the windows show comes through the calls below.
 *
 * The engine only engages while a window holds it attached: osidebug_attach()
 * when the window opens -- which also stops the machine, as on every sibling
 * -- and osidebug_detach() when it closes, which lets the machine run on at
 * full speed with no hook installed. The FujiNet trace is the exception: it
 * records from session start.
 *
 * Calls are safe from the UI thread at any time. Inspection is meant for the
 * stopped state; while running it answers with whatever is current.
 *
 * ---- the machine, in one paragraph ----
 * The 6502 has A, X, Y, the stack pointer S (page 1), P (N V - B D I Z C) and
 * PC; it runs at 0.983 MHz (1.966 with the speed-up). The C1P maps the 600
 * board's RAM at $0000 (4K or 8K), the FujiNet card's 24K at $2000-$7FFF,
 * BASIC at $A000-$BFFF, the card's floppy PIA/ACIA at $C000 and its pipe at
 * $C200, the screen at $D000-$D3FF (32 x 32 or 64 x 16 characters), the 630's
 * colour memory at $D400-$D7FF, $D800 (write-only: the screen mode, the 630's
 * colour, the DAC), the keyboard at $DF00 (write a row select, read the
 * columns, active low; the writes also feed the DAC), the cassette ACIA at
 * $F000, the 630's tone at $F7C0/$F7E0 and the SYN600 monitor at
 * $F800-$FFFF. A frame is exactly 1/60 s: 256 lines, all of them scanned from
 * the screen memory. Nothing on a stock C1P drives IRQ or NMI.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OSIDEBUG_H
#define OSIDEBUG_H

#include <stddef.h>
#include <stdint.h>

#include "osisession.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Lazily created; lives as long as the session. */
osidebug *osidebug_get(osisession *s);

/* ---- attach / stop / go ---------------------------------------------------- */
/* Engage the engine and stop at the next instruction. Idempotent. */
void osidebug_attach(osidebug *d);
/* Disengage and let the machine run. Breakpoints are kept for the next
 * attach. */
void osidebug_detach(osidebug *d);
int  osidebug_is_attached(osidebug *d);

int  osidebug_is_stopped(osidebug *d);
void osidebug_stop(osidebug *d);         /* break at the next instruction */
void osidebug_resume(osidebug *d);       /* "run" */
/* Why the machine last stopped ("stopped at $FF00", "breakpoint: exec $FD00",
 * "wrote $D085 = $41 (was $20) at $FF6D", "read $C200 = $2C at $1234", "step
 * at $FF02", "frame at $FD15", "JAM at $1234", ...) and the PC the machine
 * stopped at, -1 if none or running. A write names its writer (the
 * instruction before the stop) and the value it replaced; a reason without an
 * address of its own ends " at $xxxx" (the PC). osidebug_is_stopped() turns
 * true only once the reason of that stop is recorded. Writes at most dstsz-1
 * bytes; returns the length. */
int  osidebug_stop_reason(osidebug *d, char *dst, int dstsz, int *address);
/* Bumped by every stop (pause, breakpoint, step), after its reason is
 * recorded and before osidebug_is_stopped() turns true; frontends recentre
 * their views on the PC when it changes. */
uint64_t osidebug_stop_serial(osidebug *d);
/* Bumped whenever a command ran or the machine stopped/resumed or something
 * was edited, so a window knows when to refresh. */
unsigned osidebug_generation(osidebug *d);

/* ---- the prompt ------------------------------------------------------------ */
/* Run one command; "help" lists them: step [n], over, out, frame [n],
 * scanline [n], run, stop, runto <addr>, break <addr>[-<end>] [cond],
 * bpr/bpw/bpa <addr>[-<end>] [cond] (data reads, writes, either), delete
 * <id|addr>, enable/disable <id>, clear, breaks, print <expr>, regs, set <reg>
 * <expr>, mem <space> <addr> [len] (cpu, vram, color, card), poke <space>
 * <addr> <val...>, stack, video [section], screen [row], keys, sound, tape,
 * card, floppy, pipe, label <addr> <name>, labels [file], disasm [addr] [n],
 * trace [on|off|clear|n], watch [[space] expr|low-high], unwatch <n|all>,
 * find [space] [hex] <bytes> | find [space] text <string>, save <kind>
 * <file>.
 * Expressions: numbers ($D000, 0xD000, D000h, 53248, %1010, o17 octal),
 * registers (a x y s p pc, the flags n v b d i z c), [addr] a CPU byte (no
 * side effects), w[addr] a little-endian word, cpu[] vram[] color[] card[]
 * the four spaces, labels, vpos hpos frame cycles, in a breakpoint condition
 * `value`, `addr` and `old` (the value before a write; the same as `value`
 * for a read or an execute); C operators with C precedence. Output text into
 * dst; returns its length. */
int  osidebug_command(osidebug *d, const char *command, char *dst, int dstsz);
/* Completions for a prefix (commands, registers and labels), one per line.
 * Returns the count. */
int  osidebug_completions(osidebug *d, const char *prefix, char *dst, int dstsz);

/* ---- stepping shortcuts (the toolbar) -------------------------------------- */
/* All of these act only while stopped. */
void osidebug_step(osidebug *d);          /* F7: one instruction */
/* F8: over a JSR (run until the instruction after it is reached with S back
 * where it was); any other instruction is a plain step. */
void osidebug_step_over(osidebug *d);
/* Shift+F8: until the routine returns: an RTS or RTI that takes S above where
 * it was when out began. */
void osidebug_step_out(osidebug *d);
void osidebug_scanline(osidebug *d, int n);   /* until the beam has moved n lines */
void osidebug_frame(osidebug *d, int n);      /* until n more frames are complete */
/* Run until PC == addr. */
void osidebug_run_to(osidebug *d, uint16_t addr);

/* ---- CPU --------------------------------------------------------------------- */
typedef struct {
    int pc;                 /* the instruction about to run */
    uint8_t a, x, y, s, p;
    int n, v, b, d, i, z, c;          /* P decoded */
    uint8_t stack[8];       /* $0100+S+1 ... : what an RTS would pull first */
    int stack_n;            /* how many of those are on the stack (S < $FF) */
    uint64_t cycles;        /* CPU cycles since power-on */
    uint64_t instructions;
    uint64_t undocumented;  /* undocumented opcodes executed */
    int jammed;             /* a JAM stopped the CPU (BREAK frees it) */
    int in_reset;           /* BREAK is held: the CPU sits in reset */
    int irq, nmi;           /* the lines (nothing on a stock C1P drives them) */
    int vpos, hpos;         /* the beam: the line (0-255), the CPU cycle in it */
    uint32_t frame;
    uint32_t cpu_hz;        /* 983040 or 1966080 */
    int machine;            /* OSI_MACHINE_* */
} osidebug_cpu;
void osidebug_cpu_get(osidebug *d, osidebug_cpu *out);
/* Registers for osidebug_cpu_set() and the prompt's `set`. */
typedef enum {
    OSI_REG_A = 0, OSI_REG_X, OSI_REG_Y, OSI_REG_S, OSI_REG_P, OSI_REG_PC,
    OSI_REG_N, OSI_REG_V, OSI_REG_B, OSI_REG_D, OSI_REG_I, OSI_REG_Z, OSI_REG_C,
    OSI_REG_COUNT
} osidebug_reg;
const char *osidebug_reg_name(int reg);           /* "A", ..., "PC", "N", ... */
/* Only while stopped. */
void osidebug_cpu_set(osidebug *d, int reg, int value);

/* ---- memory ------------------------------------------------------------------- */
/* The four address spaces. Reads have no side effects (the pipe's GETC does
 * not pop, the keyboard reads the matrix as it is). */
typedef enum {
    OSI_SPACE_CPU = 0,    /* the CPU's view, $0000-$FFFF, as a read would see it */
    OSI_SPACE_VRAM,       /* the 1K screen memory ($D000-$D3FF) */
    OSI_SPACE_COLOR,      /* the 630's 1K colour memory ($D400-$D7FF), 4 bits a cell */
    OSI_SPACE_CARD        /* the FujiNet card's 24K RAM ($2000-$7FFF), on or off */
} osidebug_space;
const char *osidebug_space_name(int space);       /* "CPU", "Screen", "Colour", "Card RAM" */
int  osidebug_space_size(osidebug *d, int space);
/* Fill dst with n bytes from addr; returns n, or 0 when the machine is not
 * running. Addresses past a space's end read $FF. */
int  osidebug_read(osidebug *d, int space, uint32_t addr, uint8_t *dst, int n);
/* A debugger edit: RAM, the screen, the colour memory, the card's RAM, and
 * $D800 (CPU space); ROM and the I/O registers are not writable (ignored). */
void osidebug_write(osidebug *d, int space, uint32_t addr, uint8_t value);

/* ---- disassembly -------------------------------------------------------------- */
typedef struct {
    uint16_t address;
    int is_pc;
    int has_breakpoint;      /* an enabled execute breakpoint covers it */
    int bp_disabled;         /* only a disabled one does (the grey dot) */
    int length;              /* 1-3 */
    char bytes[16];          /* "20 00 FD" */
    char label[48];
    char disasm[64];         /* "JSR   $FD00" (undocumented opcodes marked *) */
    char comment[64];        /* a target's label, or "I/O: keyboard" */
} osidebug_line;
/* Up to `max` lines starting at `addr`. Returns the count; *pc_line is the
 * index of the PC's line in `out`, -1 when not among them. */
int  osidebug_disassemble(osidebug *d, uint16_t addr, osidebug_line *out,
                          int max, int *pc_line);
/* The address `rows` disassembly rows before (negative) or after `addr` --
 * for scrolling, and for "Follow PC" (PC a third of the way down). Backwards
 * is a best guess. */
int  osidebug_row_address(osidebug *d, uint16_t addr, int rows);
/* Address of a label, or -1. Label of an address into dst (may be empty). */
int  osidebug_label_address(osidebug *d, const char *label);
int  osidebug_address_label(osidebug *d, uint16_t addr, char *dst, int dstsz);
int  osidebug_set_label(osidebug *d, uint16_t addr, const char *label);
/* Load a symbol file: ld65's -Ln label file (VICE's "al C:1234 .name"), a
 * ca65/ld65 -m map's export list, or a plain "AAAA name" list. Built-in
 * labels: the SYN600 monitor's entry points (RESET $FF00, INPUTC $FD00, the
 * disk boot $FC00, OUTCH $BF2D ...), BASIC's, the I/O registers (KBD $DF00,
 * CTRL $D800, SCREEN $D000, COLOR $D400, TAPE_SR/TAPE_DR $F000/$F001,
 * TONE $F7C0, CTL630 $F7E0) and the card's (FLOPIN $C000, FLOPOT $C002,
 * DISK_SR $C010, DISK_DR $C011, PIPE_GETC $C200 ... PIPE_TICK $C202).
 * Message into msg; returns labels loaded or -1. */
int  osidebug_load_symbols(osidebug *d, const char *path, char *msg, int msgsz);

/* ---- video: the screen memory, the 630's colour and $D800 -------------------------
 *
 * The 600 board scans its 1K of screen memory the whole frame: 32 x 32
 * characters (each 8 dots doubled, 8 lines) or, with $D800 bit 0 set, 64 x 16
 * (8 dots, 16 lines: each glyph line twice), into a 512 x 256 raster. A TV
 * shows the middle: 24 x 24 from $D085 or 48 x 12 from $D08B. The glyphs are
 * the chgsup2 character generator's 256. With a 630 and $D800 bit 1 set, each
 * cell's nibble in $D400-$D7FF colours it: bit 0 inverts, bits 1-3 are red,
 * green and blue, and the background is a dim version of the colour. The
 * picture is drawn line by line as the beam passes, so a write shows from the
 * beam on.
 *
 * Every view is an XRGB image; `scale` multiplies it (1 and up). */

#define OSIDEBUG_RASTER_W 512
#define OSIDEBUG_RASTER_H 256

typedef struct {
    uint8_t d800;             /* the control register as last written */
    int wide;                 /* 64 x 16 (bit 0) */
    int color_on;             /* bit 1, and a 630 is fitted */
    int dac_on;               /* bit 4 */
    int cols, rows;           /* 32 x 32 or 64 x 16 */
    int has630;
    int area;                 /* osi_area */
    int vis_col0, vis_row0, vis_cols, vis_rows;   /* the visible area in cells */
    int line, lines;          /* the beam line now (0-255), and 256 */
    int cycle_in_line, cycles_per_line;
    uint32_t frame;
    uint32_t writes_frame;    /* screen/colour writes this frame so far */
    uint32_t writes_last;     /* ... and in the last whole one */
} osidebug_video;
void osidebug_video_get(osidebug *d, osidebug_video *out);

/* The 630's 16 cell colours: the background (index 0-15 = the nibble) and
 * the foreground a set dot gets. */
uint32_t osidebug_color_rgb(int nibble, int foreground);
const char *osidebug_color_name(int nibble);        /* "white", "red", ..., "inverse red" */

typedef enum {
    OSIDEBUG_VIEW_FRAME = 0,  /* the visible area of the last finished frame (what the
                                 display shows) */
    OSIDEBUG_VIEW_RASTER,     /* the whole 512 x 256 raster of the last frame, the
                                 visible area outlined */
    OSIDEBUG_VIEW_BEAM,       /* the raster as the beam draws it: lines above the beam
                                 this frame, the rest from the last frame, dimmed */
    OSIDEBUG_VIEW_CELLS,      /* the screen memory as character codes, a cell each */
    OSIDEBUG_VIEW_COLORS,     /* the colour memory as swatches, a cell each */
    OSIDEBUG_VIEW_CHARSET     /* the 256 glyphs, 16 x 16 */
} osidebug_view_kind;
/* Overlays, drawn on the picture before it is scaled. */
#define OSIDEBUG_F_VISIBLE  0x001u    /* the visible area's outline */
#define OSIDEBUG_F_GRID     0x002u    /* cell borders */
#define OSIDEBUG_F_BEAM     0x008u    /* the beam's line */
#define OSIDEBUG_F_HEAT     0x020u    /* cells written this frame, brighter the more */
#define OSIDEBUG_F_DIRTY    0x040u    /* cells that changed since the last frame */
#define OSIDEBUG_VIEW_MAX_W 512
#define OSIDEBUG_VIEW_MAX_H 512
#define OSIDEBUG_VIEW_MAX_PIXELS (OSIDEBUG_VIEW_MAX_W * OSIDEBUG_VIEW_MAX_H)
/* A view as an XRGB image; ends with the pixel size in *w,*h (dst NULL asks
 * for the size only). Size dst by OSIDEBUG_VIEW_MAX_PIXELS * scale * scale.
 * Returns 1 when drawn. */
int  osidebug_video_view(osidebug *d, int view, unsigned flags, int scale,
                         uint32_t *dst, size_t cap, int *w, int *h);
/* The screen cell under pixel (x, y) of a view drawn at `scale`, or -1 (not
 * on a cell). For CHARSET, row and col are the glyph's (code = row * 16 + col). */
int  osidebug_video_hit(osidebug *d, int view, int x, int y, int scale, int *row, int *col);

/* One cell, for the hover and pin readout. */
typedef struct {
    int row, col;             /* in the current mode's grid */
    uint16_t addr;            /* $D000 + row * cols + col */
    int visible;              /* inside the visible area */
    uint8_t code;             /* the character code */
    int color;                /* the colour nibble (-1 without a 630) */
    uint32_t fg, bg;          /* how it is drawn now */
    uint32_t writes;          /* writes that hit it since the engine attached */
    int last_pc;              /* the last writer's PC, -1 if never written */
    uint32_t last_frame;
    int last_line;
    uint64_t last_cycle;
    int last_old;             /* the value before that write */
} osidebug_cell;
int  osidebug_cell_get(osidebug *d, int row, int col, osidebug_cell *out);

/* The screen/colour write log: every write while attached, newest last. */
typedef struct {
    uint64_t cycle;
    uint32_t frame;
    int line;
    uint16_t pc;
    uint16_t addr;            /* $D000-$D7FF */
    uint8_t value, old;
} osidebug_screen_write;
typedef struct {
    uint16_t low, high;       /* inclusive; $D000, $D7FF for all */
    int changes_only;         /* only writes that changed the cell */
    int this_frame;           /* only this frame's */
} osidebug_screen_filter;
int  osidebug_screen_writes(osidebug *d, const osidebug_screen_filter *filter,
                            osidebug_screen_write *out, int max);
void osidebug_screen_writes_clear(osidebug *d);

/* ---- the keyboard, sound, the cassette ------------------------------------------ */
typedef struct {
    int machine;
    uint8_t row_select;       /* $DF00 as last written */
    uint8_t matrix[8];        /* keys down per row (1 = down), joysticks included */
    uint8_t reads_as;         /* what a read of $DF00 returns now */
    int shift_lock;
    int break_held;
    /* sound */
    int dac_on;               /* $D800 bit 4 (Series II), or the Series I's setting */
    uint8_t dac_value;        /* $DF00's last write, the DAC's input */
    int tone_on;              /* the 630's $F7E0 bit 1 */
    uint8_t tone_div;         /* $F7C0 */
    int tone_hz;              /* 49152 / div, 0 when off */
    uint8_t ctl630;           /* $F7E0 */
    uint64_t audio_samples;   /* produced since power-on */
    /* the cassette ACIA at $F000 */
    uint8_t acia_cr, acia_sr, acia_rdr, acia_tdr;
    int tape_playing, tape_recording;
    uint32_t tape_pos, tape_len, tape_recorded;
    int baud;                 /* 300 at /16 */
} osidebug_io;
void osidebug_io_get(osidebug *d, osidebug_io *out);

/* Accesses of the I/O registers ($C000-$C2FF, $D800, $DF00, $F000-$F001,
 * $F7C0, $F7E0) while attached, oldest first. */
typedef struct {
    uint64_t cycle;
    uint32_t frame;
    uint16_t pc;
    uint16_t addr;
    uint8_t value;
    uint8_t is_write;
} osidebug_io_event;
int  osidebug_io_events(osidebug *d, osidebug_io_event *out, int max);
void osidebug_io_events_clear(osidebug *d);

/* ---- the FujiNet card ------------------------------------------------------------ */
typedef struct {
    int present;
    int link_up;
    uint8_t enabled;          /* C1P_SET_*: bit 0-2 the RAM blocks, bit 3 the floppy */
    uint8_t saved;            /* the NVRAM's */
    uint8_t forced_off;       /* the DIP switches' */
    uint8_t prefs;            /* CONFIG's: bit 0 48 x 12, 1 colour, 2 32 x 28 */
    /* the floppy: the PIA at $C000 and the ACIA at $C010 */
    uint8_t pia_ora, pia_ddra, pia_cra, pia_orb, pia_ddrb, pia_crb;
    uint8_t pia_in_a;         /* port A as the CPU reads it */
    int drive;                /* 0-3: A-D */
    int track[4];             /* each drive's head */
    int head_loaded;
    int writing;              /* the write gate is open */
    int present_mask;         /* drives with a disk (bit 0 A ... 3 D) */
    int wprot_mask;
    int index;                /* the index hole is under the sensor */
    uint32_t rev_pos_us;      /* how far into the revolution (0-199999) */
    int slot;                 /* the frame slot under the head (0-2207), -1 in the hole */
    uint8_t acia_cr, acia_sr, acia_rdr;
    int track_loaded;         /* the track under the head is in the buffer */
    /* the pipe at $C200 */
    uint8_t pipe_status;      /* as STATUS reads it */
    int pipe_avail;           /* bytes waiting in GETC */
    int pipe_tx;              /* bytes PUTC has queued */
    uint8_t tick;             /* the 1 kHz TICK */
    int link_state;           /* 0 idle, 1 waiting for a reply, 2 orphaned */
} osidebug_card;
void osidebug_card_get(osidebug *d, osidebug_card *out);
/* One line: "FujiNet card: RAM on, floppy on, link up; drive A track 12". */
int  osidebug_card_info(osidebug *d, char *dst, int dstsz);

/* ---- FujiNet: the card's socket, as FujiBus packets ------------------------------ */
typedef struct {
    uint64_t serial;
    int      to_host;       /* 1: FujiNet -> C1P, 0: C1P -> FujiNet */
    int      device, command, length;   /* from the FujiBus header, -1 if short */
    int      nbytes;
    uint8_t  data[64];      /* the decoded packet's first bytes */
    char     text[96];      /* "C1P -> FujiNet 70 F4 READ HOST SLOTS (6 bytes)" */
    uint32_t repeat;        /* the same exchange back to back, shown "xN" */
} osidebug_fuji_packet;
/* Recorded from session start, attached or not. The newest `max`, oldest
 * first; returns the count. */
int  osidebug_fujinet_trace(osidebug *d, osidebug_fuji_packet *out, int max);
void osidebug_fujinet_trace_clear(osidebug *d);
/* The card's link, pipe and floppy, as text lines. Returns length. */
int  osidebug_fujinet_state(osidebug *d, char *dst, int dstsz);

/* ---- breakpoints -------------------------------------------------------------- */
typedef enum {
    OSIDEBUG_BP_EXEC = 1,    /* the instruction at the address is about to run */
    OSIDEBUG_BP_READ = 2,    /* a data read (not an opcode fetch; dummy reads count) */
    OSIDEBUG_BP_WRITE = 4,   /* a write */
    OSIDEBUG_BP_ACCESS = 6   /* read or write as one entry */
} osidebug_bp_type;
typedef struct {
    int id;
    int type;                /* one osidebug_bp_type */
    uint16_t start, end;     /* CPU addresses */
    int enabled;
    unsigned hits;
    char condition[128];
} osidebug_breakpoint;
/* Execute breakpoint at addr: added if absent, removed if present. Returns
 * 1 when one is now set. */
int  osidebug_breakpoint_toggle(osidebug *d, uint16_t addr);
int  osidebug_breakpoint_check(osidebug *d, uint16_t addr);
/* Returns the new id, or -1 if the condition does not parse or the type is
 * invalid. */
int  osidebug_breakpoint_add(osidebug *d, int type, uint16_t start, uint16_t end,
                             const char *condition);
void osidebug_breakpoint_remove(osidebug *d, int id);
void osidebug_breakpoint_enable(osidebug *d, int id, int enabled);
int  osidebug_breakpoint_list(osidebug *d, osidebug_breakpoint *out, int max);
void osidebug_breakpoint_clear(osidebug *d);
void osidebug_breakpoint_clear_hits(osidebug *d);

/* ---- symbols (built-ins and loaded, for a Symbols tab) ------------------------- */
#define OSIDEBUG_SYM_ANY  (-1)
int  osidebug_symbols_count(osidebug *d);
int  osidebug_symbols_get(osidebug *d, int index, uint16_t *addr, char *name, int namesz,
                          int *bank);
int  osidebug_symbols_filter(osidebug *d, const char *text, int *out, int max);
void osidebug_clear_symbols(osidebug *d);

/* ---- the trace ring ----------------------------------------------------------- */
typedef struct {
    uint16_t pc;
    uint8_t a, x, y, s, p;
    uint8_t len, bytes[3];
    uint64_t cycles;
    int16_t vpos, hpos;
    uint32_t frame;
} osidebug_trace;
/* The ring keeps the newest 65536; it is allocated on the first enable, has
 * its own lock (a reader never waits for a frame) and records nothing while
 * the machine is parked or BREAK is held. */
void osidebug_trace_enable(osidebug *d, int on);
int  osidebug_trace_enabled(osidebug *d);
/* Newest first; returns entries copied. */
int  osidebug_trace_read(osidebug *d, osidebug_trace *out, int max);
void osidebug_trace_clear(osidebug *d);
int  osidebug_trace_count(osidebug *d);
/* "FD00  AD 00 DF  LDA   $DF00   A=00 X=00 Y=00 S=FD P=24". Returns the length. */
int  osidebug_trace_format(const osidebug_trace *t, char *dst, int dstsz);
enum { OSIDEBUG_TRACE_ALL = 0, OSIDEBUG_TRACE_BRANCHES, OSIDEBUG_TRACE_RANGE };
/* 1 if the entry passes the filter (BRANCHES: jumps, branches, calls, returns,
 * BRK; RANGE: pc in low..high). */
int  osidebug_trace_match(const osidebug_trace *t, int filter, uint16_t low, uint16_t high);

/* ---- memory search and the memory map ----------------------------------------- */
#define OSIDEBUG_SEARCH_NOCASE 1
int  osidebug_search(osidebug *d, int space, const uint8_t *pat, int patlen, uint8_t mask,
                     int flags, uint32_t from, uint32_t to, uint32_t *out, int max);
int  osidebug_search_next(osidebug *d, int space, const uint8_t *pat, int patlen, uint8_t mask,
                          int flags, uint32_t from, int backward, uint32_t *found);

typedef struct {
    uint16_t low, high;
    int readable, writable;
    char name[48];
} osidebug_region;
/* Ordered, gap-free regions covering $0000-$FFFF as mapped now ("RAM 8K",
 * "card RAM block 1" or "open bus (card RAM off)", "BASIC", "floppy PIA",
 * "pipe", "screen", "colour (630)", "control $D800", "keyboard", "cassette
 * ACIA", "630 tone", "SYN600"). Returns the count (under 32). */
int  osidebug_memory_map(osidebug *d, osidebug_region *out, int max);

/* ---- files -------------------------------------------------------------------- */
/* Save with the path a native file picker supplied. kind: "dis" ($0000-$FFFF
 * as code, RAM and ROM regions only), "mem" (the 64K CPU view), "vram" (1K),
 * "color" (1K), "card" (the card's 24K), "screen" (the frame as a PPM),
 * "raster" (the whole raster as a PPM), "text" (the visible screen as text),
 * "regs" (CPU, video, I/O and card state as text). Message into msg; returns
 * 0 or -1. */
int  osidebug_save(osidebug *d, const char *kind, const char *path, char *msg, int msgsz);

#ifdef __cplusplus
}
#endif

#endif /* OSIDEBUG_H */
