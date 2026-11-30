/*
 * roms.c -- the ROMs the C1P runs, built in (tools/roms/, embedded by
 * tools/roms/embed-roms.py at the maintainer's direction; COMPLIANCE.md).
 * Preferences lists them; Machine > BASIC picks the $B000 one.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "osisession.h"

static const osi_rom_item s_items[] = {
    {"SYN600 monitor", "monde01.u13", 0x800, 0x95A44D2E, "$F800-$FFFF"},
    {"BASIC 1", "basus01.u9", 0x800, 0xF4F5DEC0, "$A000-$A7FF"},
    {"BASIC 2", "basus02.u10", 0x800, 0x0039EF6A, "$A800-$AFFF"},
    {"BASIC 3 (original)", "basus03.u11", 0x800, 0xCA25F8C1, "$B000-$B7FF"},
    {"BASIC 3 (fixed)", "basic3.rom", 0x800, 0xAC37D575, "$B000-$B7FF"},
    {"BASIC 4", "basus04.u12", 0x800, 0x8EE6030E, "$B800-$BFFF"},
    {"Character generator", "chgsup2.u41", 0x800, 0x735F5E0A, "the 256 glyphs"},
};

int osisession_rom_item_count(void)
{
    return (int)(sizeof s_items / sizeof s_items[0]);
}

const osi_rom_item *osisession_rom_item(int i)
{
    return i >= 0 && i < osisession_rom_item_count() ? &s_items[i] : 0;
}
