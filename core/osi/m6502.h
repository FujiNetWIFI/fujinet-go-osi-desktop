/*
 * m6502.h -- the NMOS 6502 of the Ohio Scientific Challenger 1P.
 *
 * Bus-exact: every cycle is one call to read() or write(), in the order and
 * at the addresses the real chip puts on the bus, dummy reads and the double
 * write of a read-modify-write included. That matters on this machine: the
 * FujiNet card's GETC register pops a byte on ANY read, so a program that
 * works here must work on the hardware, and the card spots a reset from the
 * vector fetch ($FFFC then $FFFD) because J1 has no RESET line.
 *
 * All 256 opcodes: the documented set, the stable undocumented ones (SLO RLA
 * SRE RRA SAX LAX DCP ISC ANC ALR ARR SBX and the NOP family), the unstable
 * ones as the chip usually behaves (ANE and LXA with the constant $EE, SHA SHX
 * SHY TAS with the high-byte AND and the page-cross address glitch, LAS), and
 * JAM, which halts until reset. Decimal mode is the NMOS one: N, V and Z come
 * from the binary sum. Checked against Tom Harte's per-cycle 6502 tests and
 * Klaus Dormann's functional and decimal tests (core/tests/m6502_*).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OSI_M6502_H
#define OSI_M6502_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M6502_C 0x01
#define M6502_Z 0x02
#define M6502_I 0x04
#define M6502_D 0x08
#define M6502_B 0x10
#define M6502_U 0x20
#define M6502_V 0x40
#define M6502_N 0x80

/* One bus cycle. `cycles` in the CPU struct is the index of the cycle the
 * call belongs to (it advances after the call), so a device can stamp it. */
typedef uint8_t (*m6502_read_fn)(void *ctx, uint16_t addr);
typedef void (*m6502_write_fn)(void *ctx, uint16_t addr, uint8_t val);

typedef struct m6502 {
    uint16_t pc;
    uint8_t a, x, y, s, p;

    uint64_t cycles;          /* bus cycles since power-on */
    uint64_t instrs;          /* instructions completed */
    uint64_t undocumented;    /* undocumented opcodes executed */

    uint16_t op_pc;           /* the address of the instruction last started */
    uint8_t opcode;           /* and its opcode */

    unsigned irq;             /* IRQ sources holding the line low (a mask) */
    bool nmi;                 /* the NMI line, true = low (asserted) */
    bool nmi_latch;           /* a falling edge not yet taken */
    bool jammed;              /* a JAM opcode stopped the CPU; reset frees it */
    bool irq_skip;            /* CLI/PLP just cleared I: no IRQ for one more instruction */
    bool irq_force;           /* SEI/PLP set I with the line low: the IRQ comes anyway */

    void *ctx;
    m6502_read_fn read;
    m6502_write_fn write;
} m6502_t;

/* The kinds m6502_step reports, for the debugger. */
#define M6502_STEP_INSTR 0    /* one instruction ran */
#define M6502_STEP_IRQ   1    /* the IRQ sequence ran (7 cycles) */
#define M6502_STEP_NMI   2    /* the NMI sequence ran (7 cycles) */
#define M6502_STEP_JAM   3    /* jammed: one idle cycle passed */

void m6502_init(m6502_t *c, void *ctx, m6502_read_fn read, m6502_write_fn write);

/* The reset sequence, run now: two reads at PC, three stack reads (S goes down
 * by three, nothing is written), then the vector from $FFFC and $FFFD. I is
 * set; a JAM is cleared. 7 cycles. */
void m6502_reset(m6502_t *c);

/* Runs one instruction, or takes a pending interrupt instead, and returns
 * one of M6502_STEP_*. Interrupts are polled between instructions; the I
 * flag a CLI, SEI or PLP changes counts only from the next instruction on,
 * as on the chip. */
int m6502_step(m6502_t *c);

/* The interrupt lines. IRQ is level triggered and wired-OR: each source
 * holds one bit of the mask. NMI takes the falling edge. */
void m6502_set_irq(m6502_t *c, unsigned source, bool asserted);
void m6502_set_nmi(m6502_t *c, bool asserted);

/* ---- the disassembler ---- */
#define M6502_DASM_UNDOC  0x01  /* an undocumented opcode */
#define M6502_DASM_CALL   0x02  /* JSR: step over runs to the return */
#define M6502_DASM_RET    0x04  /* RTS, RTI */
#define M6502_DASM_JUMP   0x08  /* JMP: target is the destination (abs only) */
#define M6502_DASM_BRANCH 0x10  /* a conditional branch: target is where it goes */
#define M6502_DASM_JAM    0x20  /* JAM */
#define M6502_DASM_BRK    0x40  /* BRK */

/* The addressing modes. */
enum {
    M6502_AM_IMP = 0, M6502_AM_ACC, M6502_AM_IMM, M6502_AM_ZP, M6502_AM_ZPX,
    M6502_AM_ZPY, M6502_AM_ABS, M6502_AM_ABX, M6502_AM_ABY, M6502_AM_IND,
    M6502_AM_IZX, M6502_AM_IZY, M6502_AM_REL
};

typedef struct {
    char text[32];            /* "LDA $D085,X", undocumented ones lower-case-free */
    char mnemonic[4];
    int mode;                 /* M6502_AM_* */
    int length;               /* 1-3 */
    unsigned flags;           /* M6502_DASM_* */
    int32_t target;           /* branch/jump/call destination, or the operand
                                 address of a memory operand; -1 when none */
} m6502_dasm_t;

/* Decodes the instruction at `pc` from the bytes in `b` (b[0] the opcode, up
 * to three). Returns the length. */
int m6502_dasm(uint16_t pc, const uint8_t b[3], m6502_dasm_t *out);
/* The length of an opcode's instruction, 1-3. */
int m6502_oplen(uint8_t opcode);
/* The number of bus cycles an opcode takes at least (no page cross, branch
 * not taken). */
int m6502_opcycles(uint8_t opcode);

#ifdef __cplusplus
}
#endif

#endif /* OSI_M6502_H */
