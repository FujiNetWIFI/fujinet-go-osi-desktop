/*
 * osividtab -- the Video tab's controller. All four frontends draw the same
 * tab from it, so what they own is widgets: a view and zoom chooser, overlay
 * toggles, a picture, the inspector and five tables. It sits over the
 * engine's public video API (osidebug.h: osidebug_video_view and friends), so
 * it needs no hook of its own:
 *   - the machine is only READ, under the host lock, a call at a time. The
 *     picture is rebuilt only when something it shows changed, into one reused
 *     buffer, on the caller's (UI) thread;
 *   - hover and pin are state here (a screen cell each), so a mouse move never
 *     re-renders the picture: draw the marks from osivid_tab_marks() over the
 *     cached image. A pinned cell is re-read at every refresh;
 *   - pixels are 0xFFRRGGBB (opaque);
 *   - one table of overlays and one env-var parser, so the frontends cannot
 *     disagree.
 *
 * The C1P scans its 1K of screen memory the whole frame (32 x 32 or 64 x 16
 * characters by $D800 bit 0) and a TV shows the middle; the 630 colours each
 * cell from its nibble at $D400-$D7FF. Every per-cell fact is the machine's own
 * tracking of the cell's writes; every per-row fact is a character row.
 *
 * Views: Display is the visible area of the frame the C1P last finished;
 * Raster is the whole 512 x 256 the board scans, the visible area outlined;
 * Beam is the raster as the beam draws it, the lines it has passed this frame
 * and the rest from the last, dimmed; Cells is the screen memory as character
 * codes; Colours is the colour memory as swatches; Charset is the 256 glyphs.
 *
 * UI thread only. Not thread-safe. osivid_tab_text() builds the tables
 * without a picture, so a console command may create a tab, ask for the text
 * and free it.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef OSIVIDTAB_H
#define OSIVIDTAB_H

#include <stdint.h>

#include "osidebug.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct osivid_tab osivid_tab;

enum osivid_view {
    OSIVID_V_DISPLAY = 0,   /* the visible area of the last finished frame */
    OSIVID_V_RASTER,        /* the whole 512 x 256 raster, the visible area outlined */
    OSIVID_V_BEAM,          /* the raster as the beam draws it, the rest last frame's, dimmed */
    OSIVID_V_CELLS,         /* the screen memory as character codes */
    OSIVID_V_COLORS,        /* the colour memory as swatches */
    OSIVID_V_CHARSET,       /* the 256 glyphs */
    OSIVID_V_COUNT
};

/* Overlays: one table, a bit per entry. */
enum {
    OSIVID_OV_VISIBLE = 1u << 0,   /* the visible area's outline */
    OSIVID_OV_GRID    = 1u << 1,   /* cell borders */
    OSIVID_OV_BEAM    = 1u << 2,   /* the beam's line */
    OSIVID_OV_HEAT    = 1u << 3,   /* cells written this frame, brighter the more */
    OSIVID_OV_DIRTY   = 1u << 4,   /* cells that changed since the last frame */
    OSIVID_OV_ALL     = 0x1Fu
};
typedef struct {
    unsigned bit;
    const char *name;           /* the env name: visible, grid, beam, heat, dirty */
    const char *label;          /* the checkbox text */
} osivid_overlay_info;
const osivid_overlay_info *osivid_overlays(int *count);
const char *osivid_view_name(int view);            /* "Display", ... */
const char *osivid_view_key(int view);             /* "display", ... (env) */

/* Right-hand sections. */
enum { OSIVID_S_CELL = 0, OSIVID_S_REGISTERS, OSIVID_S_COLOURS, OSIVID_S_ROWS,
       OSIVID_S_WRITES, OSIVID_S_TIMING, OSIVID_S_COUNT };
const char *osivid_section_name(int section);      /* "Cell", "Registers", "Colours",
                                                      "Rows", "Writes", "Timing" */
const char *osivid_section_key(int section);
/* A section by name or prefix ("cell", "reg", ...); -1 if none. */
int  osivid_section_from_name(const char *name);

/* d is the debugger the tab adds the Break on writes breakpoint to; NULL
 * makes Break on writes return -1. */
osivid_tab *osivid_tab_new(osidebug *dbg);
void        osivid_tab_free(osivid_tab *tab);

/* ---- what to show (they mark the picture stale) ------------------------------------ */
void     osivid_tab_set_view(osivid_tab *tab, int view);
int      osivid_tab_view(const osivid_tab *tab);
void     osivid_tab_set_overlays(osivid_tab *tab, unsigned ovl);
unsigned osivid_tab_overlays(const osivid_tab *tab);
/* 1, 2, 3, 4, 6, 8, 12, 16, or 0 for "fit the viewport". */
void     osivid_tab_set_zoom(osivid_tab *tab, int zoom);
int      osivid_tab_zoom(const osivid_tab *tab);
void     osivid_tab_set_viewport(osivid_tab *tab, int wide, int high);
const int *osivid_zooms(int *count);

/*
 * The scripted-capture variables, read once by osivid_tab_new:
 *   OSI_DEBUGGER_VIDEO_VIEW      display raster beam cells colours charset   (a prefix is enough)
 *   OSI_DEBUGGER_VIDEO_OVERLAYS  visible,grid,beam,heat,dirty | all | none
 *   OSI_DEBUGGER_VIDEO_ZOOM      1..16 or fit
 *   OSI_DEBUGGER_VIDEO_SECTION   cell registers colours rows writes timing   (names, never indexes)
 * Returns the starting section, OSIVID_S_CELL when unset.
 */
int osivid_tab_env_section(const osivid_tab *tab);

/* ---- refresh ------------------------------------------------------------------------ */
#define OSIVID_TAB_PICTURE 1u   /* repaint the picture (osivid_tab_picture) */
#define OSIVID_TAB_TABLES  2u   /* refill the status line and the sections */
#define OSIVID_TAB_OFF     4u   /* no machine: show osivid_tab_why() instead of a picture */

unsigned osivid_tab_refresh(osivid_tab *tab, int force);

/* ---- the picture ------------------------------------------------------------------- */
const uint32_t *osivid_tab_picture(osivid_tab *tab, int *wide, int *high);
const char     *osivid_tab_why(const osivid_tab *tab);
int             osivid_tab_effective_zoom(const osivid_tab *tab);

/* ---- the tables -------------------------------------------------------------------- */
const char *osivid_tab_status(const osivid_tab *tab);        /* two lines, '\n' between */

/* Registers: $D800 raw and decoded bit by bit, the 630's $F7C0/$F7E0, the
 * keyboard's row select (the DAC's input). */
typedef struct {
    const char *name;           /* "$D800", "MODE", "COLOUR", "DAC", "$F7C0", "$F7E0", "$DF00" */
    int addr;                   /* the register, or -1 for the derived rows */
    uint8_t raw;
    char value[24];             /* "$13" / "64 x 16" / "491.5 Hz" */
    char meaning[128];
    char last[56];              /* "frame 12 pc $0834" -- the newest write, "never" */
    int age;                    /* refreshes since it last changed */
} osivid_reg;
#define OSIVID_REG_FADE 12
int osivid_tab_regs(const osivid_tab *tab, const osivid_reg **out);

/* Colours: the 630's 16 nibbles. */
typedef struct {
    int nibble;                 /* 0-15 */
    const char *name;           /* "red", "inverse red" */
    uint32_t fg, bg;            /* 0xFFRRGGBB */
    long cells;                 /* visible cells holding this nibble */
    int inspected;              /* the inspected cell has it */
} osivid_swatch;
int osivid_tab_swatches(const osivid_tab *tab, const osivid_swatch **out);

/* Rows: the character rows of the current mode (32 or 16). */
typedef struct {
    int row;
    int scanline;               /* the raster line it starts at */
    int visible;                /* inside the visible area */
    uint16_t addr;              /* its first cell */
    char text[68];              /* its characters as text ('.' for graphics) */
    int writes;                 /* writes into the row this frame so far */
    int last_pc;                /* the newest writer found in the log, -1 none */
    int last_col;
    uint32_t last_frame;
    int beam;                   /* the beam is drawing this row now */
} osivid_row;
int osivid_tab_rows(const osivid_tab *tab, const osivid_row **out);

/* Writes: the screen/colour write log, filtered, oldest first. */
#define OSIVID_WRITES_MAX 1000
typedef struct {
    int this_frame;
    int changes_only;
    int colour_only;            /* only the colour memory's */
    int inspected_cell;
    int inspected_row;
} osivid_write_filter;
void osivid_tab_set_write_filter(osivid_tab *tab, const osivid_write_filter *filter);
void osivid_tab_write_filter(const osivid_tab *tab, osivid_write_filter *out);
int  osivid_tab_writes(const osivid_tab *tab, const osidebug_screen_write **out);
/* "frame 12 line 48 pc $FF6D  $D085 row 4 col 5 = $41 'A' (was $20)". */
int  osivid_write_text(const osidebug_screen_write *write, char *dst, int dstsz);
void osivid_tab_clear_writes(osivid_tab *tab);

int  osivid_tab_timing(const osivid_tab *tab, const char *const **lines);
int  osivid_tab_beam_permille(const osivid_tab *tab);

/* A section as plain text (the console's `video [section]`). */
int  osivid_tab_text(osivid_tab *tab, int section, char *dst, int dstsz);

/* ---- hover, pin ---------------------------------------------------------------------- */
typedef struct {
    int valid;
    int row, col;               /* the cell, in the current mode's grid; for Charset the glyph */
    int glyph;                  /* the Charset view: the glyph's code, else -1 */
    osidebug_cell cell;         /* the engine's view of the cell */
    int scanline;
    char text[512];             /* ready-made inspector text */
} osivid_pixel;
int  osivid_tab_hover(osivid_tab *tab, int posx, int posy);
void osivid_tab_pin(osivid_tab *tab, int posx, int posy);
void osivid_tab_unpin(osivid_tab *tab);
void osivid_tab_pin_cell(osivid_tab *tab, int row, int col);
const osivid_pixel *osivid_tab_pixel(const osivid_tab *tab);
int  osivid_tab_marks(const osivid_tab *tab, int hover[4], int pin[4]);
/* "Break on writes": a write breakpoint on the inspected cell's screen (and,
 * with a 630, colour) address. The breakpoint's id, or -1. */
int  osivid_tab_break_on_cell(osivid_tab *tab);
int  osivid_tab_can_break(const osivid_tab *tab);

#ifdef __cplusplus
}
#endif

#endif
