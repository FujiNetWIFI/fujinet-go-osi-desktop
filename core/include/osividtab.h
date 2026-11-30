/*
 * osividtab -- the Video tab's controller. All four frontends draw the same
 * tab from it, so what they own is widgets: a view and zoom chooser, overlay
 * toggles, a picture, the inspector and five tables. It sits over the
 * engine's public video API (osidebug.h: osidebug_video_view and friends), so
 * it needs no hook of its own:
 *
 *   - the machine is only READ, under the host lock, a call at a time. The
 *     picture is rebuilt only when something it shows changed, into one reused
 *     buffer, on the caller's (UI) thread;
 *   - hover and pin are state here (a VRAM cell each), so a mouse move never
 *     re-renders the picture: draw the marks from osivid_tab_marks() over the
 *     cached image. A pinned cell is re-read at every refresh;
 *   - pixels are 0xFFRRGGBB (opaque), in the machine's real pens;
 *   - one table of overlays and one env-var parser, so the frontends cannot
 *     disagree.
 *
 * The Channel F has one 128 x 64 VRAM of 2-bit values that the CPU fills a
 * cell at a time through ports 1, 4 and 5 and a strobe on port 0; the
 * picture is drawn from the WHOLE VRAM at the vertical blank, and each of the
 * 64 rows picks its palette from the values in columns 125 and 126. Every
 * per-row fact below is therefore a VRAM row (scanline = row * lines per
 * row), and every per-cell fact is the machine's own tracking of the cell's
 * writes.
 *
 * Views: Display is the frame the console last finished (the 102 x 58 visible
 * cells); Decoded is the whole VRAM, hidden columns and rows hatched and every
 * cell coloured by its row's palette; Beam is what a CRT shows, the rows the
 * beam has passed this frame as they were when it drew them and the rest from
 * the last frame, dimmed; Values is the whole VRAM's raw 0-3 values as flat
 * false colours; Live is the VRAM as it is now, drawn the way Display is. All
 * of them work running or stopped.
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
    OSIVID_V_DISPLAY = 0,   /* the last finished frame, as the display shows it (204 x 232) */
    OSIVID_V_DECODED,       /* the whole VRAM (256 x 256), hatched outside the visible area, by row palette */
    OSIVID_V_BEAM,          /* the frame as the beam draws it, the rest last frame's, dimmed (204 x 232) */
    OSIVID_V_VALUES,        /* the whole VRAM's raw values, one false colour each (256 x 256) */
    OSIVID_V_LIVE,          /* the VRAM as it is now, drawn like Display (204 x 232) */
    OSIVID_V_COUNT
};

/* Overlays: one table, a bit per entry (the engine's OSIDEBUG_F_* set). */
enum {
    OSIVID_OV_VISIBLE = 1u << 0,   /* the visible area's outline (Decoded, Values) */
    OSIVID_OV_GRID    = 1u << 1,   /* cell borders (zoom 2 and up) */
    OSIVID_OV_PALCOLS = 1u << 2,   /* mark columns 125-126, the palette columns (Decoded, Values) */
    OSIVID_OV_BEAM    = 1u << 3,   /* the beam's line */
    OSIVID_OV_CURSOR  = 1u << 4,   /* the cell the next strobe writes (ports 4 and 5) */
    OSIVID_OV_HEAT    = 1u << 5,   /* cells written this frame, brighter the more */
    OSIVID_OV_DIRTY   = 1u << 6,   /* cells that changed since the last frame */
    OSIVID_OV_PALROWS = 1u << 7,   /* a tick at the left of rows whose palette changed this frame */
    OSIVID_OV_ALL     = 0xFFu
};
typedef struct {
    unsigned bit;
    const char *name;           /* the env name: visible, grid, ... */
    const char *label;          /* the checkbox text */
} osivid_overlay_info;
const osivid_overlay_info *osivid_overlays(int *count);
const char *osivid_view_name(int view);            /* "Display", ... */
const char *osivid_view_key(int view);             /* "display", ... (env) */

/* Right-hand sections. */
enum { OSIVID_S_PIXEL = 0, OSIVID_S_REGISTERS, OSIVID_S_COLOURS, OSIVID_S_LINES,
       OSIVID_S_WRITES, OSIVID_S_TIMING, OSIVID_S_COUNT };
const char *osivid_section_name(int section);
const char *osivid_section_key(int section);
/* A section by name or prefix ("pixel", "reg", ...); -1 if none. */
int  osivid_section_from_name(const char *name);

/* d is the debugger the tab adds the Break on writes breakpoint to and reads
 * the port log from; NULL makes Break on writes return -1 and the Registers'
 * last-write column "never" (the picture and tables still read the machine).
 * The picture and the tables are allocated on first use. */
osivid_tab *osivid_tab_new(osidebug *dbg);
void        osivid_tab_free(osivid_tab *tab);

/* ---- what to show (they mark the picture stale) ------------------------------------ */
void     osivid_tab_set_view(osivid_tab *tab, int view);
int      osivid_tab_view(const osivid_tab *tab);
void     osivid_tab_set_overlays(osivid_tab *tab, unsigned ovl);
unsigned osivid_tab_overlays(const osivid_tab *tab);
/* 1, 2, 3, 4, 6, 8, 12, 16, or 0 for "fit the viewport" (the largest of
 * those that fits both ways). A zoom whose picture would pass 17 million
 * pixels is lowered to the largest that does not. */
void     osivid_tab_set_zoom(osivid_tab *tab, int zoom);
int      osivid_tab_zoom(const osivid_tab *tab);
/* the room the picture has, for Fit; call when the widget resizes */
void     osivid_tab_set_viewport(osivid_tab *tab, int wide, int high);
/* the zoom steps the chooser offers (0 = Fit first) */
const int *osivid_zooms(int *count);

/*
 * The scripted-capture variables, read once by osivid_tab_new:
 *   OSI_DEBUGGER_VIDEO_VIEW      display decoded beam values live   (a prefix is enough)
 *   OSI_DEBUGGER_VIDEO_OVERLAYS  visible,grid,palcols,beam,cursor,heat,dirty,palrows | all | none
 *   OSI_DEBUGGER_VIDEO_ZOOM      1..16 or fit
 *   OSI_DEBUGGER_VIDEO_SECTION   pixel registers colours lines writes timing   (names, never indexes)
 * Returns the starting section, OSIVID_S_PIXEL when unset.
 */
int osivid_tab_env_section(const osivid_tab *tab);

/* ---- refresh ------------------------------------------------------------------------ */
#define OSIVID_TAB_PICTURE 1u   /* repaint the picture (osivid_tab_picture) */
#define OSIVID_TAB_TABLES  2u   /* refill the status line and the sections */
#define OSIVID_TAB_OFF     4u   /* no machine: show osivid_tab_why() instead of a picture */

/* Take the machine's state, update the trackers, and say what to redraw.
 * force: redraw everything. Works running (a changing frame, ports and VRAM
 * repaint it) and stopped. */
unsigned osivid_tab_refresh(osivid_tab *tab, int force);

/* ---- the picture ------------------------------------------------------------------- */
/*
 * The rendered picture, 0xFFRRGGBB, valid until the next refresh or set_*.
 * NULL when there is none (no machine): osivid_tab_why() says why, and the tab
 * should show that text.
 */
const uint32_t *osivid_tab_picture(osivid_tab *tab, int *wide, int *high);
const char     *osivid_tab_why(const osivid_tab *tab);
int             osivid_tab_effective_zoom(const osivid_tab *tab);

/* ---- the tables -------------------------------------------------------------------- */
const char *osivid_tab_status(const osivid_tab *tab);        /* two lines, '\n' between */

/* Registers: the four output latches (ports 0, 1, 4, 5) raw, complemented and
 * decoded, then the cell the next strobe writes and the sound mode. */
typedef struct {
    const char *name;           /* "PORT 0", ..., "CELL", "SOUND" */
    int port;                   /* 0, 1, 4, 5, or -1 for the derived rows */
    uint8_t raw, comp;          /* the latch, and ~latch (port rows) */
    char value[24];             /* "$50" / "row 12 col 40 = 1" / "1 kHz" */
    char meaning[128];
    char last[56];              /* "frame 12 pc $0834" -- the newest OUT to it, "never" */
    int age;                    /* refreshes since it last changed (OSIVID_REG_FADE+: not recent) */
} osivid_reg;
#define OSIVID_REG_FADE 12
int osivid_tab_regs(const osivid_tab *tab, const osivid_reg **out);

/* Colours: the four palettes, four values each (16 entries, palette-major). */
typedef struct {
    int palette;                /* 0-3 */
    const char *palette_name;   /* "black & white", ... */
    int value;                  /* 0-3 */
    int pen;                    /* 0-7 */
    const char *name;           /* the colour: "light blue" */
    uint32_t rgb;               /* 0xFFRRGGBB */
    int rows;                   /* rows using the palette (all four values of it share it) */
    long cells;                 /* cells of those rows holding this value */
    int inspected;              /* the inspected cell has this palette and value */
} osivid_swatch;
int osivid_tab_swatches(const osivid_tab *tab, const osivid_swatch **out);

/* Lines: the 64 VRAM rows. */
typedef struct {
    int row;                    /* 0-63 */
    int scanline;               /* the beam line the row starts at: row * lines per row */
    int rows_lines;             /* lines per row (4 NTSC, 5 PAL) */
    int visible;                /* inside rows 4-61 */
    int palette;                /* from columns 125 and 126 */
    const char *palette_name;
    uint32_t background;        /* 0xFFRRGGBB, value 0 of that palette */
    int writes;                 /* strobes into the row this frame so far (the log's tail) */
    int pal_writes;             /* ... of those, into the palette columns */
    int last_pc;                /* the newest writer found in the log, -1 none */
    int last_col;
    uint32_t last_frame;
    int beam;                   /* the beam is drawing this row now */
} osivid_line_row;
int osivid_tab_lines(const osivid_tab *tab, const osivid_line_row **out);

/* Writes: the VRAM write log, filtered, oldest first (the newest
 * OSIVID_WRITES_MAX that match). The log holds strobes while the debugger is
 * attached. */
#define OSIVID_WRITES_MAX 1000
typedef struct {
    int this_frame;             /* only this frame's */
    int changes_only;           /* only writes that changed the cell */
    int palette_cols;           /* only columns 125-127 */
    int inspected_cell;         /* only the inspected cell's */
    int inspected_row;          /* only the inspected cell's row */
} osivid_write_filter;
void osivid_tab_set_write_filter(osivid_tab *tab, const osivid_write_filter *filter);
void osivid_tab_write_filter(const osivid_tab *tab, osivid_write_filter *out);
int  osivid_tab_writes(const osivid_tab *tab, const osidebug_vram_write **out);
/* One write as a table line: "frame 12 line 48 pc $0834  row 12 col 40 = 1 (was 2)". */
int  osivid_write_text(const osidebug_vram_write *write, char *dst, int dstsz);
/* Forget the log (the engine's own clear). */
void osivid_tab_clear_writes(osivid_tab *tab);

/* the timing section, as ready-made "label\tvalue" lines */
int  osivid_tab_timing(const osivid_tab *tab, const char *const **lines);
/* where the beam is in the whole frame, 0..1000 (0 when unknown) */
int  osivid_tab_beam_permille(const osivid_tab *tab);

/* A section as plain text (the console's `video [section]` shares it). The
 * Pixel text describes the inspected cell, or the one the next strobe writes
 * when none is. Refreshes the tables itself, so a fresh tab works. */
int  osivid_tab_text(osivid_tab *tab, int section, char *dst, int dstsz);

/* ---- hover, pin ---------------------------------------------------------------------- */
typedef struct {
    int valid;
    int row, col;               /* the VRAM cell */
    int visible;                /* inside columns 4-105 and rows 4-61 */
    const char *hidden_why;     /* "palette column", "left border", ... or NULL */
    int value;                  /* 0-3 */
    int palette;                /* the row's */
    const char *palette_name;
    int pen;                    /* 0-7 */
    const char *colour;         /* the pen's name */
    uint32_t rgb;               /* 0xFFRRGGBB */
    int scanline;               /* the beam line the row starts at */
    uint32_t writes;            /* strobes that hit the cell since the debugger attached */
    int last_pc;                /* the last writer's PC, -1 if never written */
    uint32_t last_frame;
    int last_line;
    uint64_t last_cycle;
    int last_old;               /* the value before that write */
    char text[512];             /* ready-made inspector text */
} osivid_pixel;

/* x, y in picture pixels at the current zoom; a point that is not on a cell
 * (or -1,-1: the pointer left) clears the hover. Returns 1 when the
 * inspector changed. */
int  osivid_tab_hover(osivid_tab *tab, int posx, int posy);
void osivid_tab_pin(osivid_tab *tab, int posx, int posy);      /* a click; the same cell unpins */
void osivid_tab_unpin(osivid_tab *tab);
/* inspect a cell directly (the Writes and Lines tables' rows); hover or pin */
void osivid_tab_pin_cell(osivid_tab *tab, int row, int col);
/* the pinned cell if any, else the hovered one, else NULL */
const osivid_pixel *osivid_tab_pixel(const osivid_tab *tab);
/* rectangles x,y,w,h in picture pixels for the marks drawn over the picture;
 * bit0 of the result: hover mark valid, bit1: pin mark valid (a cell the view
 * does not show has no mark) */
int  osivid_tab_marks(const osivid_tab *tab, int hover[4], int pin[4]);
/* "Break on writes": a VRAM breakpoint on the inspected cell (OSIDEBUG_BP_VRAM,
 * one cell). Not added twice. The breakpoint's id, or -1 (no cell, no debugger). */
int  osivid_tab_break_on_pixel(osivid_tab *tab);
/* 1 when "Break on writes" has a cell to break on now */
int  osivid_tab_can_break(const osivid_tab *tab);

/* ---- a read-only accessor over the machine's geometry (vidview.c) ------------------- */
/* Lines per VRAM row (4 NTSC, 5 PAL), the line the vertical blank begins at
 * and the one it ends at. Returns 0 when no machine runs. */
int  osidebug_video_geometry(osidebug *d, int *lines_per_row, int *vbstart, int *vbend);

#ifdef __cplusplus
}
#endif

#endif
