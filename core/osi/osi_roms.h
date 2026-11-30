/*
 * osi_roms.h -- the Challenger 1P's ROMs, generated into osi_roms.c by
 * tools/roms/embed-roms.py from tools/roms/ (MAME's sb2m600b set).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OSI_ROMS_H
#define OSI_ROMS_H

#include <stdint.h>

extern const uint8_t osi_rom_monitor[0x800];       /* monde01.u13: SYN600 at $F800 */
extern const uint8_t osi_rom_basic1[0x800];        /* basus01.u9: $A000 */
extern const uint8_t osi_rom_basic2[0x800];        /* basus02.u10: $A800 */
extern const uint8_t osi_rom_basic3[0x800];        /* basus03.u11: $B000, original */
extern const uint8_t osi_rom_basic3_fixed[0x800];  /* basic3.rom: $B000, fixed */
extern const uint8_t osi_rom_basic4[0x800];        /* basus04.u12: $B800 */
extern const uint8_t osi_rom_chargen[0x800];       /* chgsup2.u41: the glyphs */

#endif /* OSI_ROMS_H */
