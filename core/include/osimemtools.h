/*
 * Watches, range parsing, memory-search queries and breakpoint descriptions,
 * kept in the core so the debugger windows only lay them out. Every call
 * takes the address SPACE it means (osidebug_space): the Memory tab has four
 * (CPU, VRAM, COLOR, CARD), and a watch, a Go To, a Find or a highlight
 * belongs to the space that was selected when it was made.
 *
 * Addresses by space (bare 1-4 digit tokens are hex unless they name a label;
 * labels, $hex, 0x, D000h, %bin, o17 octal and expressions work as in the
 * console):
 *   CPU      $0000-$FFFF
 *   VRAM     0-$3FF       an offset into the screen memory; "row,col" in the
 *                          current mode's grid works too ("4,5")
 *   COLOR    0-$3FF       the same for the 630's colour memory
 *   CARD     0-$5FFF      an offset into the card's 24K ($2000 is 0)
 *
 * A watch is text the user typed (an address, a label, an expression, or a
 * range low-high / low..high) shown with its live value. It is stored as text and
 * resolved every time it is shown, so loading symbols later makes a label
 * start resolving.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef OSI_MEMTOOLS_H
#define OSI_MEMTOOLS_H

#include <stdint.h>

#include "osidebug.h"

#ifdef __cplusplus
extern "C" {
#endif

/* "low..high", "low-high" (plain numbers or labels on both sides), or one
 * expression, in `space`. Returns 1 and fills low and high (inclusive,
 * low <= high), 0 if the text means nothing or lies outside the space's
 * nominal range (CPU 64K, VRAM 1K, COLOR 1K, CARD 24K). */
int osisym_parse_range(osidebug *d, int space, const char *text, uint32_t *low,
                       uint32_t *high);

/* ---- watches ---- */
#define OSIWATCH_MAX 64
/* The process-wide list, like the symbol tables: it outlives the window. */
int  osiwatch_count(void);
/* Returns the new index, or -1 if empty / full. A watch that does not resolve
 * yet is kept (it shows "?"). */
int  osiwatch_add(int space, const char *text);
void osiwatch_remove(int index);
void osiwatch_clear(void);
const char *osiwatch_text(int index);
/* The space a watch was made in (OSI_SPACE_CPU for a bad index). */
int  osiwatch_space(int index);
unsigned osiwatch_generation(void);
/* "score  $0010  $42 (66)"; other spaces say which ("4,5  screen $085  $41
 * (65)"). While the machine runs the value is "-"; a range shows its first 8
 * bytes. Returns the length. */
int  osiwatch_format(osidebug *d, int index, char *dst, int dstsz);
/* The range a watch covers (for "show in Memory"; its space is
 * osiwatch_space). 1 if it resolves. */
int  osiwatch_range(osidebug *d, int index, uint32_t *low, uint32_t *high);

/* ---- memory search ---- */
enum { OSISEARCH_HEX = 0, OSISEARCH_TEXT };
#define OSISEARCH_MAX 32
/* Hex: byte pairs, optional "$" / "0x" / spaces. Text: one byte per
 * character, case-insensitive. Fills pat, n, mask (0xFF) and flags for
 * osidebug_search. Returns 1, or 0 for empty / malformed text. */
int osisearch_parse(int kind, const char *text, uint8_t *pat, int *n,
                    uint8_t *mask, int *flags);

/* ---- breakpoints ---- */
/* "Write  $D085-$D0FF (SCREEN)  if value != old", "Exec  $FD00 (INPUTC)". */
int osibp_describe(osidebug *d, const osidebug_breakpoint *b, char *dst,
                   int dstsz);

/* ---- memory map (CPU space) ---- */
/* The name of the region of `map` (from osidebug_memory_map) holding addr
 * ("BASIC", "card RAM block 1"), for labelling Memory rows. Fetch the map once per refresh and look rows up in it. Returns the
 * length, 0 and "" when no region covers addr. */
int osimem_region_name(const osidebug_region *map, int count, uint16_t addr,
                       char *dst, int dstsz);

/* The space's short name for tabs and text: "CPU", "VRAM", "COLOR", "CARD"
 * ("?" for a bad number). */
const char *osimem_space_name(int space);

#ifdef __cplusplus
}
#endif

#endif /* OSI_MEMTOOLS_H */
