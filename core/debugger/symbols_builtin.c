/*
 * symbols_builtin.c -- the labels every session starts with: the I/O
 * registers, the SYN600 monitor (monde01.u13 at $F800) and Microsoft BASIC
 * in ROM (basus01-04 at $A000). Only what the ROMs show was named: each entry
 * point below was found by following the code from the reset vector ($FFFC),
 * the monitor's menu (D, C, W, M) and the I/O vectors it copies to
 * $0218-$0221, and by reading what the routine does.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "symbols.h"

static const struct {
    uint16_t addr;
    const char *name;
} k_builtin[] = {
    /* ---- I/O ---- */
    { 0xC000, "FLOPIN" },       /* the 610's PIA port A: drive status in */
    { 0xC001, "FLOPCRA" },
    { 0xC002, "FLOPOT" },       /* port B: step, head, select out */
    { 0xC003, "FLOPCRB" },
    { 0xC010, "DISK_SR" },      /* the floppy's 6850 ACIA */
    { 0xC011, "DISK_DR" },
    { 0xC200, "PIPE_GETC" },    /* the FujiNet card's pipe */
    { 0xC200, "PIPE_PUTC" },
    { 0xC201, "PIPE_STATUS" },
    { 0xC201, "PIPE_CONTROL" },
    { 0xC202, "PIPE_TICK" },
    { 0xD000, "SCREEN" },
    { 0xD400, "COLOR" },        /* the 630's colour memory */
    { 0xD800, "CTRL" },         /* $D800: screen mode, colour, DAC */
    { 0xDF00, "KBD" },
    { 0xF000, "TAPE_SR" },      /* the cassette 6850 */
    { 0xF001, "TAPE_DR" },
    { 0xF7C0, "TONE" },         /* the 630's tone divisor */
    { 0xF7E0, "CTL630" },

    /* ---- the SYN600 monitor ---- */
    { 0xFC00, "DISKBOOT" },     /* JSR DISKLOAD, JMP ($00FD): the floppy boot */
    { 0xFC0C, "DISKLOAD" },     /* spin up, seek track 0, read the boot image */
    { 0xFC91, "DISKDLY" },      /* the delay loop */
    { 0xFC9C, "DISKGET" },      /* wait for the ACIA, read a byte */
    { 0xFCA6, "TAPEINIT" },     /* reset the cassette ACIA, 8N2 /16 */
    { 0xFCB1, "TAPEPUT" },      /* wait for TDRE, send A */
    { 0xFCBE, "KBDSEL" },       /* write ~A to the row select */
    { 0xFCC6, "KBDANY" },       /* read the columns, set Z when no key */
    { 0xFCCF, "KBDREAD" },      /* read the columns, inverted */
    { 0xFD00, "INPUTC" },       /* wait for a key, return its ASCII */
    { 0xFDC8, "KBDBIT" },
    { 0xFDCF, "KEYTAB" },       /* the key matrix to ASCII table */
    { 0xFE00, "MONITOR" },      /* the M option: clear the screen, hex monitor */
    { 0xFE80, "TAPEGET" },      /* wait for RDRF, read the cassette byte */
    { 0xFE93, "HEXDIG" },       /* ASCII to a nibble, $80 if not hex */
    { 0xFEAC, "SHOWADR" },      /* show the address and data at $FC-$FF */
    { 0xFECA, "HEXOUT" },
    { 0xFEDA, "HEXSHIFT" },
    { 0xFEE9, "MONGET" },       /* a monitor character: keyboard or cassette */
    { 0xFF00, "RESET" },        /* the reset entry: the D/C/W/M ? menu */
    { 0xFF5F, "MENUTEXT" },     /* "D/C/W/M ?" */
    { 0xFF69, "MONOUT" },       /* output vector target: screen, and cassette when saving */
    { 0xFF8B, "MONLOD" },       /* LOAD vector target: input from the cassette */
    { 0xFF96, "MONSAV" },       /* SAVE vector target: output to the cassette too */
    { 0xFF9B, "MONCTC" },       /* CTRL-C vector target: ctrl-C stops BASIC */
    { 0xFFBA, "MONINP" },       /* input vector target: keyboard, or cassette on LOAD */
    { 0xFFEB, "JMPINP" },       /* JMP ($0218) */
    { 0xFFEE, "JMPOUT" },       /* JMP ($021A) */
    { 0xFFF1, "JMPCTC" },       /* JMP ($021C) */
    { 0xFFF4, "JMPLOD" },       /* JMP ($021E) */
    { 0xFFF7, "JMPSAV" },       /* JMP ($0220) */
    { 0xFFFA, "VEC_NMI" },
    { 0xFFFC, "VEC_RESET" },
    { 0xFFFE, "VEC_IRQ" },
    { 0x0218, "INPVEC" },       /* the I/O vectors the monitor sets up in RAM */
    { 0x021A, "OUTVEC" },
    { 0x021C, "CTCVEC" },
    { 0x021E, "LODVEC" },
    { 0x0220, "SAVVEC" },

    /* ---- BASIC ---- */
    { 0xA274, "BASIC_WARM" },   /* print the prompt and take lines */
    { 0xA357, "BASIC_LINEIN" }, /* read a line into the buffer */
    { 0xA636, "BASIC_STOP" },   /* STOP, END and ctrl-C */
    { 0xBD11, "BASIC_COLD" },   /* the C option: MEMORY SIZE? */
    { 0xBF2D, "OUTCH" },        /* put a character on the screen */
};

void symtab_add_builtins(symtab *tab)
{
    for (unsigned idx = 0; idx < sizeof k_builtin / sizeof k_builtin[0]; idx++)
        symtab_add(tab, k_builtin[idx].addr, SYM_BANK_ANY, k_builtin[idx].name, 1);
}
