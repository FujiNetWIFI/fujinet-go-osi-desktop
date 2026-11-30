/*
 * expr -- the debugger's expression evaluator: breakpoint conditions,
 * print, set, and every address argument the prompt takes.
 *
 *   numbers     $C000  0xC000  0C000h  49152  %1010  o17 (octal)
 *   names       whatever the context resolves: registers a x y s p pc, the
 *               flags n v b d i z c, labels, vpos/hpos/frame/cycles, and
 *               value/addr/old in a breakpoint condition
 *   memory      [expr] a CPU byte, w[expr] a little-endian CPU word, and one
 *               per address space: cpu[expr], vram[expr], color[expr],
 *               card[expr] -- all side-effect free
 *   operators   C's, with C's precedence: unary - ! ~, * / %, + -, << >>,
 *               < <= > >=, == !=, &, ^, |, &&, ||
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OSI_EXPR_H
#define OSI_EXPR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* A name to a value; return 1 if known. */
    int (*name)(void *user, const char *name, long *out);
    /* A byte of memory, without side effects. space is the osidebug_space
     * (0 CPU, 1 VRAM, 2 COLOR, 3 CARD). */
    uint8_t (*read8)(void *user, int space, uint32_t addr);
    void *user;
} expr_ctx;

/* Evaluate; 0 and *out on success, -1 with a message otherwise. With a NULL
 * context, names evaluate to 0 and memory reads to 0 -- a syntax check. */
int expr_eval(const char *text, const expr_ctx *ctx, long *out, char *err, int errsz);

#ifdef __cplusplus
}
#endif

#endif /* OSI_EXPR_H */
