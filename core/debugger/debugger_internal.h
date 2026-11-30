/*
 * debugger_internal -- the engine's side of the session glue, the prompt's
 * view of the engine, and what debugger.c shares with vidview.c and the
 * prompt. Not installed.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OSI_DEBUGGER_INTERNAL_H
#define OSI_DEBUGGER_INTERNAL_H

#include "osidebug.h"
#include "host.h"
#include "osi_internal.h"
#include "symbols.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An engine for the running host, with no session: what osidebug_get() makes
 * for a session, and what the tests make directly. */
osidebug *osidebug_create(void);
void osidebug_free(osidebug *dbg);
/* The machine is about to go away (a power cycle or a stop): resume and
 * unhook, remembering whether a window held the engine. */
void osidebug_power_down(osidebug *dbg);
/* A new machine is up: hook it again if a window held the engine (which
 * stops it at its first instruction, so a power cycle can be debugged from
 * the reset vector). */
void osidebug_power_up(osidebug *dbg);
/* Feed the FujiNet trace from the card's link, from now on. */
void osidebug_fujinet_install(osidebug *dbg);

/* For the prompt (prompt.c). */
symtab *osidebug_symbols(osidebug *dbg);
/* Evaluate an expression in the machine's context; 0 or -1 with err. */
int osidebug_eval(osidebug *dbg, const char *text, long *out, char *err, int errsz);
/* Step n instructions (the prompt's `step n`). */
void osidebug_step_n(osidebug *dbg, int num);
/* Names the evaluator knows, for completion. */
extern const char *const osidebug_reg_names[];

/* The running machine, or NULL when the host is not running. Every use is
 * under osi_host_lock (or on the machine thread). */
osi_machine_t *osidebug_machine(void);

/* ---- vidview.c: what the engine shows of the video, and the prompt's text
 * views. Each takes the host lock itself. ---- */

/* The last finished raster, the engine's copy (BEAM and RASTER views). It is
 * refreshed by the instruction hook at each frame's first instruction and at
 * attach. Run lock held. */
void osidebug_video_frame_done(osidebug *dbg, osi_machine_t *mach);

/* The prompt's views. */
int osidebug_text_video(osidebug *dbg, char *dst, int dstsz);
int osidebug_text_screen(osidebug *dbg, int row, char *dst, int dstsz);
int osidebug_text_keys(osidebug *dbg, char *dst, int dstsz);
int osidebug_text_sound(osidebug *dbg, char *dst, int dstsz);
int osidebug_text_tape(osidebug *dbg, char *dst, int dstsz);
int osidebug_text_card(osidebug *dbg, char *dst, int dstsz);
int osidebug_text_floppy(osidebug *dbg, char *dst, int dstsz);
int osidebug_text_pipe(osidebug *dbg, char *dst, int dstsz);
int osidebug_text_stack(osidebug *dbg, char *dst, int dstsz);

/* "I/O: keyboard" for an I/O register address, or NULL. */
const char *osidebug_io_name(uint16_t addr);

/* Engine pieces vidview.c reaches into. All under the run lock. */
typedef struct osidebug_frame_copy {
    uint32_t raster[OSI_RASTER_W * OSI_RASTER_H];  /* the last finished frame */
    uint8_t d800;                                  /* $D800 as it was then */
    uint32_t frame;
    int valid;
} osidebug_frame_copy;
osidebug_frame_copy *osidebug_frame_of(osidebug *dbg);

#ifdef __cplusplus
}
#endif

#endif /* OSI_DEBUGGER_INTERNAL_H */
