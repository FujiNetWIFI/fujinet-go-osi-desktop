/*
 * debugger_internal -- the engine's side of the session glue, the prompt's
 * view of the engine, and what debugger.c shares with vidview.c. Not
 * installed.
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
void osidebug_free(osidebug *d);
/* The machine is about to go away (a power cycle or a stop): resume and
 * unhook, remembering whether a window held the engine. */
void osidebug_power_down(osidebug *d);
/* A new machine is up: hook it again if a window held the engine (which
 * stops it at its first instruction, so a power cycle can be debugged from
 * the reset vector). */
void osidebug_power_up(osidebug *d);
/* The opened cartridge, for symbols next to it ("" for CONFIG). */
void osidebug_set_cart_path(osidebug *d, const char *path);
/* Feed the FujiNet trace from the transport, from now on. */
void osidebug_fujinet_install(osidebug *d);

/* For the prompt (prompt.c). */
symtab *osidebug_symbols(osidebug *d);
/* Evaluate an expression in the machine's context; 0 or -1 with err. */
int osidebug_eval(osidebug *d, const char *text, long *out, char *err, int errsz);
/* Step n instructions (the prompt's `step n`). */
void osidebug_step_n(osidebug *d, int n);
/* Register names the evaluator knows, for completion. */
extern const char *const osidebug_reg_names[];
/* The ROMC stream (`romc on|off|n`): the last n bus cycles, newest last. */
typedef struct {
    uint64_t cycles;
    uint16_t pc0;
    uint8_t romc, dbus;
} osidebug_romc;
void osidebug_romc_enable(osidebug *d, int on);
int  osidebug_romc_enabled(osidebug *d);
int  osidebug_romc_read(osidebug *d, osidebug_romc *out, int max);

/* The running machine, or NULL when the host is not running. Every use is
 * under osi_host_lock (or on the machine thread). */
osi_machine_t *osidebug_machine(void);
/* The instruction about to run (the CPU has fetched its opcode: PC0 - 1). */
uint16_t osidebug_machine_pc(const osi_machine_t *m);

/* vidview.c: the prompt's views of the chip and the console. Each takes the
 * host lock. */
int osidebug_text_ports(char *dst, int dstsz);
int osidebug_text_video(char *dst, int dstsz);
int osidebug_text_pal(char *dst, int dstsz);
int osidebug_text_sound(osidebug *d, char *dst, int dstsz);
int osidebug_text_input(char *dst, int dstsz);
/* `vram [row]`: one row of values with its palette, or the visible picture. */
int osidebug_text_vram(int row, char *dst, int dstsz);
int osidebug_text_scratch(char *dst, int dstsz);
int osidebug_text_kstack(char *dst, int dstsz);
int osidebug_text_bios(char *dst, int dstsz);
/* Fix up the newest VRAM-log entry and its cell with the PC of the instruction
 * (the machine logs PC0 - 1, one short for a two-byte OUT). Under the run lock. */
void osidebug_vram_log_fix_pc(osi_machine_t *m, unsigned offs, uint16_t pc);

#ifdef __cplusplus
}
#endif

#endif /* OSI_DEBUGGER_INTERNAL_H */
