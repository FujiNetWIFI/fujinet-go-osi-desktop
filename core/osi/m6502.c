/*
 * m6502.c -- the NMOS 6502, one bus access per cycle. See m6502.h.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "m6502.h"

#include <stddef.h>

/* ---- the bus ---- */

static inline uint8_t rd(m6502_t *c, uint16_t addr)
{
    uint8_t v = c->read(c->ctx, addr);
    c->cycles++;
    return v;
}

static inline void wr(m6502_t *c, uint16_t addr, uint8_t v)
{
    c->write(c->ctx, addr, v);
    c->cycles++;
}

static inline uint8_t fetch(m6502_t *c)
{
    return rd(c, c->pc++);
}

static inline void push(m6502_t *c, uint8_t v)
{
    wr(c, (uint16_t)(0x100 | c->s), v);
    c->s--;
}

static inline uint8_t pull(m6502_t *c)
{
    c->s++;
    return rd(c, (uint16_t)(0x100 | c->s));
}

/* ---- flags ---- */

static inline void nz(m6502_t *c, uint8_t v)
{
    c->p = (uint8_t)((c->p & ~(M6502_N | M6502_Z)) | (v & M6502_N) | (v ? 0 : M6502_Z));
}

static inline void setf(m6502_t *c, uint8_t flag, bool on)
{
    c->p = on ? (uint8_t)(c->p | flag) : (uint8_t)(c->p & ~flag);
}

/* ---- addressing: each returns the effective address after the cycles the
 * chip spends finding it. RD reads skip the page-cross dummy when the page
 * does not change; WR and RMW always take it. */

enum { RD, WR, RMW };

static uint16_t ea_zp(m6502_t *c)
{
    return fetch(c);
}

static uint16_t ea_zpi(m6502_t *c, uint8_t idx)
{
    uint8_t zp = fetch(c);
    rd(c, zp);                                  /* dummy: the unindexed address */
    return (uint8_t)(zp + idx);
}

static uint16_t ea_abs(m6502_t *c)
{
    uint8_t lo = fetch(c);
    uint8_t hi = fetch(c);
    return (uint16_t)(lo | hi << 8);
}

static uint16_t ea_absi(m6502_t *c, uint8_t idx, int kind)
{
    uint16_t base = ea_abs(c);
    uint16_t ea = (uint16_t)(base + idx);
    if (kind != RD || ((base ^ ea) & 0xFF00))
        rd(c, (uint16_t)((base & 0xFF00) | (ea & 0x00FF)));   /* dummy: the high byte not yet fixed */
    return ea;
}

static uint16_t ea_izx(m6502_t *c)
{
    uint8_t zp = fetch(c);
    rd(c, zp);                                  /* dummy */
    zp = (uint8_t)(zp + c->x);
    uint8_t lo = rd(c, zp);
    uint8_t hi = rd(c, (uint8_t)(zp + 1));
    return (uint16_t)(lo | hi << 8);
}

static uint16_t ea_izy(m6502_t *c, int kind)
{
    uint8_t zp = fetch(c);
    uint8_t lo = rd(c, zp);
    uint8_t hi = rd(c, (uint8_t)(zp + 1));
    uint16_t base = (uint16_t)(lo | hi << 8);
    uint16_t ea = (uint16_t)(base + c->y);
    if (kind != RD || ((base ^ ea) & 0xFF00))
        rd(c, (uint16_t)((base & 0xFF00) | (ea & 0x00FF)));
    return ea;
}

/* The effective address for the usual groups' mode column. */
enum { M_IZX, M_ZP, M_IMM, M_ABS, M_IZY, M_ZPX, M_ABY, M_ABX, M_ZPY };

static uint16_t ea_of(m6502_t *c, int mode, int kind)
{
    switch (mode)
    {
    case M_IZX: return ea_izx(c);
    case M_ZP:  return ea_zp(c);
    case M_ABS: return ea_abs(c);
    case M_IZY: return ea_izy(c, kind);
    case M_ZPX: return ea_zpi(c, c->x);
    case M_ZPY: return ea_zpi(c, c->y);
    case M_ABY: return ea_absi(c, c->y, kind);
    case M_ABX: return ea_absi(c, c->x, kind);
    default:    return c->pc++;               /* M_IMM: the operand byte */
    }
}

static uint8_t load(m6502_t *c, int mode)
{
    return rd(c, ea_of(c, mode, RD));
}

/* ---- arithmetic ---- */

static void adc(m6502_t *c, uint8_t v)
{
    unsigned carry = c->p & M6502_C;
    if (c->p & M6502_D)
    {
        unsigned lo = (c->a & 0x0F) + (v & 0x0F) + carry;
        if (lo > 9)
            lo += 6;
        unsigned hi = (unsigned)(c->a >> 4) + (unsigned)(v >> 4) + (lo > 0x0F);
        setf(c, M6502_Z, ((c->a + v + carry) & 0xFF) == 0);
        setf(c, M6502_N, (hi & 0x08) != 0);
        setf(c, M6502_V, (((hi << 4) ^ c->a) & 0x80) && !((c->a ^ v) & 0x80));
        if (hi > 9)
            hi += 6;
        setf(c, M6502_C, hi > 0x0F);
        c->a = (uint8_t)((hi << 4) | (lo & 0x0F));
        return;
    }
    unsigned sum = c->a + v + carry;
    setf(c, M6502_V, (~(c->a ^ v) & (c->a ^ sum) & 0x80) != 0);
    setf(c, M6502_C, sum > 0xFF);
    c->a = (uint8_t)sum;
    nz(c, c->a);
}

static void sbc(m6502_t *c, uint8_t v)
{
    unsigned borrow = (c->p & M6502_C) ? 0 : 1;
    unsigned diff = (unsigned)c->a - v - borrow;
    uint8_t bin = (uint8_t)diff;
    bool vflag = ((c->a ^ v) & (c->a ^ bin) & 0x80) != 0;
    if (c->p & M6502_D)
    {
        int lo = (c->a & 0x0F) - (v & 0x0F) - (int)borrow;
        int hi = (c->a >> 4) - (v >> 4);
        if (lo & 0x10)
        {
            lo -= 6;
            hi--;
        }
        if (hi & 0x10)
            hi -= 6;
        c->a = (uint8_t)(((hi & 0x0F) << 4) | (lo & 0x0F));
    }
    else
        c->a = bin;
    setf(c, M6502_C, diff < 0x100);
    setf(c, M6502_V, vflag);
    nz(c, bin);
}

static void cmp(m6502_t *c, uint8_t reg, uint8_t v)
{
    setf(c, M6502_C, reg >= v);
    nz(c, (uint8_t)(reg - v));
}

static uint8_t asl(m6502_t *c, uint8_t v)
{
    setf(c, M6502_C, v & 0x80);
    v = (uint8_t)(v << 1);
    nz(c, v);
    return v;
}

static uint8_t lsr(m6502_t *c, uint8_t v)
{
    setf(c, M6502_C, v & 0x01);
    v >>= 1;
    nz(c, v);
    return v;
}

static uint8_t rol(m6502_t *c, uint8_t v)
{
    unsigned in = c->p & M6502_C;
    setf(c, M6502_C, v & 0x80);
    v = (uint8_t)(v << 1 | in);
    nz(c, v);
    return v;
}

static uint8_t ror(m6502_t *c, uint8_t v)
{
    unsigned in = (c->p & M6502_C) ? 0x80 : 0;
    setf(c, M6502_C, v & 0x01);
    v = (uint8_t)(v >> 1 | in);
    nz(c, v);
    return v;
}

static uint8_t inc(m6502_t *c, uint8_t v)
{
    v++;
    nz(c, v);
    return v;
}

static uint8_t dec(m6502_t *c, uint8_t v)
{
    v--;
    nz(c, v);
    return v;
}

/* A read-modify-write: read, write the old value back, write the new one. */
typedef uint8_t (*rmw_fn)(m6502_t *c, uint8_t v);

static uint8_t rmw(m6502_t *c, int mode, rmw_fn fn)
{
    uint16_t ea = ea_of(c, mode, RMW);
    uint8_t v = rd(c, ea);
    wr(c, ea, v);
    v = fn(c, v);
    wr(c, ea, v);
    return v;
}

static void store(m6502_t *c, int mode, uint8_t v)
{
    wr(c, ea_of(c, mode, WR), v);
}

/* SHA, SHX, SHY, TAS: the value stored is ANDed with the high byte of the
 * base address plus one, and when the index carries into the high byte the
 * stored value replaces it on the address bus. */
static void sh_store(m6502_t *c, uint16_t base, uint8_t idx, uint8_t v)
{
    uint16_t ea = (uint16_t)(base + idx);
    rd(c, (uint16_t)((base & 0xFF00) | (ea & 0x00FF)));
    uint8_t val = (uint8_t)(v & ((base >> 8) + 1));
    if ((base ^ ea) & 0xFF00)
        ea = (uint16_t)((ea & 0x00FF) | (val << 8));
    wr(c, ea, val);
}

static void branch(m6502_t *c, bool taken)
{
    int8_t off = (int8_t)fetch(c);
    if (!taken)
        return;
    rd(c, c->pc);                               /* dummy: the next opcode */
    uint16_t dest = (uint16_t)(c->pc + off);
    if ((dest ^ c->pc) & 0xFF00)
        rd(c, (uint16_t)((c->pc & 0xFF00) | (dest & 0x00FF)));
    c->pc = dest;
}

/* The interrupt sequence shared by BRK, IRQ and NMI (the opcode cycle and the
 * second one already spent). */
static void interrupt(m6502_t *c, uint16_t vector, bool brk)
{
    push(c, (uint8_t)(c->pc >> 8));
    push(c, (uint8_t)c->pc);
    push(c, (uint8_t)(c->p | M6502_U | (brk ? M6502_B : 0)));
    c->p |= M6502_I;
    uint8_t lo = rd(c, vector);
    uint8_t hi = rd(c, (uint16_t)(vector + 1));
    c->pc = (uint16_t)(lo | hi << 8);
}

/* ---- public ---- */

void m6502_init(m6502_t *c, void *ctx, m6502_read_fn read, m6502_write_fn write)
{
    *c = (m6502_t){0};
    c->ctx = ctx;
    c->read = read;
    c->write = write;
    c->s = 0xFD;
    c->p = M6502_U | M6502_I;
}

void m6502_reset(m6502_t *c)
{
    c->jammed = false;
    c->nmi_latch = false;
    rd(c, c->pc);
    rd(c, c->pc);
    for (int i = 0; i < 3; i++)
    {
        rd(c, (uint16_t)(0x100 | c->s));
        c->s--;
    }
    c->p |= M6502_I | M6502_U;
    uint8_t lo = rd(c, 0xFFFC);
    uint8_t hi = rd(c, 0xFFFD);
    c->pc = (uint16_t)(lo | hi << 8);
}

void m6502_set_irq(m6502_t *c, unsigned source, bool asserted)
{
    if (asserted)
        c->irq |= source;
    else
        c->irq &= ~source;
}

void m6502_set_nmi(m6502_t *c, bool asserted)
{
    if (asserted && !c->nmi)
        c->nmi_latch = true;
    c->nmi = asserted;
}

static bool s_undoc_ready;
static uint8_t s_undoc_map[256];

static void undoc_init(void)
{
    for (int op = 0; op < 256; op++)
    {
        m6502_dasm_t d;
        uint8_t b[3] = {(uint8_t)op, 0, 0};
        m6502_dasm(0, b, &d);
        s_undoc_map[op] = (d.flags & M6502_DASM_UNDOC) ? 1 : 0;
    }
    s_undoc_ready = true;
}

int m6502_step(m6502_t *c)
{
    if (c->jammed)
    {
        rd(c, 0xFFFF);
        return M6502_STEP_JAM;
    }

    if (c->nmi_latch)
    {
        c->nmi_latch = false;
        c->op_pc = c->pc;
        rd(c, c->pc);
        rd(c, c->pc);
        interrupt(c, 0xFFFA, false);
        return M6502_STEP_NMI;
    }
    bool skip = c->irq_skip, force = c->irq_force;
    c->irq_skip = c->irq_force = false;
    if (c->irq && (force || (!(c->p & M6502_I) && !skip)))
    {
        c->op_pc = c->pc;
        rd(c, c->pc);
        rd(c, c->pc);
        interrupt(c, 0xFFFE, false);
        return M6502_STEP_IRQ;
    }

    if (!s_undoc_ready)
        undoc_init();

    c->op_pc = c->pc;
    uint8_t op = fetch(c);
    c->opcode = op;
    if (s_undoc_map[op])
        c->undocumented++;

    /* The I flag a CLI, SEI or PLP leaves takes effect one instruction late:
     * the chip polled the line before the flag changed. */
    uint8_t p_before = c->p;
    bool i_delay = false;

    uint8_t v;
    uint16_t ea;

    switch (op)
    {
    /* ---- loads ---- */
    case 0xA9: case 0xA5: case 0xB5: case 0xAD: case 0xBD: case 0xB9: case 0xA1: case 0xB1:
    {
        static const int modes[8] = {M_IZX, M_ZP, M_IMM, M_ABS, M_IZY, M_ZPX, M_ABY, M_ABX};
        c->a = load(c, modes[(op >> 2) & 7]);
        nz(c, c->a);
        break;
    }
    case 0xA2: c->x = load(c, M_IMM); nz(c, c->x); break;
    case 0xA6: c->x = load(c, M_ZP);  nz(c, c->x); break;
    case 0xB6: c->x = load(c, M_ZPY); nz(c, c->x); break;
    case 0xAE: c->x = load(c, M_ABS); nz(c, c->x); break;
    case 0xBE: c->x = load(c, M_ABY); nz(c, c->x); break;
    case 0xA0: c->y = load(c, M_IMM); nz(c, c->y); break;
    case 0xA4: c->y = load(c, M_ZP);  nz(c, c->y); break;
    case 0xB4: c->y = load(c, M_ZPX); nz(c, c->y); break;
    case 0xAC: c->y = load(c, M_ABS); nz(c, c->y); break;
    case 0xBC: c->y = load(c, M_ABX); nz(c, c->y); break;

    /* ---- stores ---- */
    case 0x85: store(c, M_ZP, c->a); break;
    case 0x95: store(c, M_ZPX, c->a); break;
    case 0x8D: store(c, M_ABS, c->a); break;
    case 0x9D: store(c, M_ABX, c->a); break;
    case 0x99: store(c, M_ABY, c->a); break;
    case 0x81: store(c, M_IZX, c->a); break;
    case 0x91: store(c, M_IZY, c->a); break;
    case 0x86: store(c, M_ZP, c->x); break;
    case 0x96: store(c, M_ZPY, c->x); break;
    case 0x8E: store(c, M_ABS, c->x); break;
    case 0x84: store(c, M_ZP, c->y); break;
    case 0x94: store(c, M_ZPX, c->y); break;
    case 0x8C: store(c, M_ABS, c->y); break;

    /* ---- the ALU group: ORA AND EOR ADC CMP SBC ---- */
    case 0x09: case 0x05: case 0x15: case 0x0D: case 0x1D: case 0x19: case 0x01: case 0x11:
    case 0x29: case 0x25: case 0x35: case 0x2D: case 0x3D: case 0x39: case 0x21: case 0x31:
    case 0x49: case 0x45: case 0x55: case 0x4D: case 0x5D: case 0x59: case 0x41: case 0x51:
    case 0x69: case 0x65: case 0x75: case 0x6D: case 0x7D: case 0x79: case 0x61: case 0x71:
    case 0xC9: case 0xC5: case 0xD5: case 0xCD: case 0xDD: case 0xD9: case 0xC1: case 0xD1:
    case 0xE9: case 0xE5: case 0xF5: case 0xED: case 0xFD: case 0xF9: case 0xE1: case 0xF1:
    case 0xEB:
    {
        static const int modes[8] = {M_IZX, M_ZP, M_IMM, M_ABS, M_IZY, M_ZPX, M_ABY, M_ABX};
        v = load(c, op == 0xEB ? M_IMM : modes[(op >> 2) & 7]);
        switch (op >> 5)
        {
        case 0: c->a |= v; nz(c, c->a); break;
        case 1: c->a &= v; nz(c, c->a); break;
        case 2: c->a ^= v; nz(c, c->a); break;
        case 3: adc(c, v); break;
        case 6: cmp(c, c->a, v); break;
        default: sbc(c, v); break;
        }
        break;
    }

    case 0xE0: cmp(c, c->x, load(c, M_IMM)); break;
    case 0xE4: cmp(c, c->x, load(c, M_ZP)); break;
    case 0xEC: cmp(c, c->x, load(c, M_ABS)); break;
    case 0xC0: cmp(c, c->y, load(c, M_IMM)); break;
    case 0xC4: cmp(c, c->y, load(c, M_ZP)); break;
    case 0xCC: cmp(c, c->y, load(c, M_ABS)); break;

    case 0x24: case 0x2C:
        v = load(c, op == 0x24 ? M_ZP : M_ABS);
        setf(c, M6502_Z, (c->a & v) == 0);
        c->p = (uint8_t)((c->p & ~(M6502_N | M6502_V)) | (v & (M6502_N | M6502_V)));
        break;

    /* ---- shifts and INC/DEC ---- */
    case 0x0A: rd(c, c->pc); c->a = asl(c, c->a); break;
    case 0x4A: rd(c, c->pc); c->a = lsr(c, c->a); break;
    case 0x2A: rd(c, c->pc); c->a = rol(c, c->a); break;
    case 0x6A: rd(c, c->pc); c->a = ror(c, c->a); break;
    case 0x06: rmw(c, M_ZP, asl); break;
    case 0x16: rmw(c, M_ZPX, asl); break;
    case 0x0E: rmw(c, M_ABS, asl); break;
    case 0x1E: rmw(c, M_ABX, asl); break;
    case 0x46: rmw(c, M_ZP, lsr); break;
    case 0x56: rmw(c, M_ZPX, lsr); break;
    case 0x4E: rmw(c, M_ABS, lsr); break;
    case 0x5E: rmw(c, M_ABX, lsr); break;
    case 0x26: rmw(c, M_ZP, rol); break;
    case 0x36: rmw(c, M_ZPX, rol); break;
    case 0x2E: rmw(c, M_ABS, rol); break;
    case 0x3E: rmw(c, M_ABX, rol); break;
    case 0x66: rmw(c, M_ZP, ror); break;
    case 0x76: rmw(c, M_ZPX, ror); break;
    case 0x6E: rmw(c, M_ABS, ror); break;
    case 0x7E: rmw(c, M_ABX, ror); break;
    case 0xE6: rmw(c, M_ZP, inc); break;
    case 0xF6: rmw(c, M_ZPX, inc); break;
    case 0xEE: rmw(c, M_ABS, inc); break;
    case 0xFE: rmw(c, M_ABX, inc); break;
    case 0xC6: rmw(c, M_ZP, dec); break;
    case 0xD6: rmw(c, M_ZPX, dec); break;
    case 0xCE: rmw(c, M_ABS, dec); break;
    case 0xDE: rmw(c, M_ABX, dec); break;

    /* ---- register ops ---- */
    case 0xE8: rd(c, c->pc); c->x++; nz(c, c->x); break;
    case 0xCA: rd(c, c->pc); c->x--; nz(c, c->x); break;
    case 0xC8: rd(c, c->pc); c->y++; nz(c, c->y); break;
    case 0x88: rd(c, c->pc); c->y--; nz(c, c->y); break;
    case 0xAA: rd(c, c->pc); c->x = c->a; nz(c, c->x); break;
    case 0x8A: rd(c, c->pc); c->a = c->x; nz(c, c->a); break;
    case 0xA8: rd(c, c->pc); c->y = c->a; nz(c, c->y); break;
    case 0x98: rd(c, c->pc); c->a = c->y; nz(c, c->a); break;
    case 0xBA: rd(c, c->pc); c->x = c->s; nz(c, c->x); break;
    case 0x9A: rd(c, c->pc); c->s = c->x; break;

    /* ---- flags ---- */
    case 0x18: rd(c, c->pc); c->p &= ~M6502_C; break;
    case 0x38: rd(c, c->pc); c->p |= M6502_C; break;
    case 0x58: rd(c, c->pc); c->p &= ~M6502_I; i_delay = true; break;
    case 0x78: rd(c, c->pc); c->p |= M6502_I; i_delay = true; break;
    case 0xB8: rd(c, c->pc); c->p &= ~M6502_V; break;
    case 0xD8: rd(c, c->pc); c->p &= ~M6502_D; break;
    case 0xF8: rd(c, c->pc); c->p |= M6502_D; break;

    /* ---- the stack ---- */
    case 0x48: rd(c, c->pc); push(c, c->a); break;
    case 0x08: rd(c, c->pc); push(c, (uint8_t)(c->p | M6502_B | M6502_U)); break;
    case 0x68:
        rd(c, c->pc);
        rd(c, (uint16_t)(0x100 | c->s));
        c->a = pull(c);
        nz(c, c->a);
        break;
    case 0x28:
        rd(c, c->pc);
        rd(c, (uint16_t)(0x100 | c->s));
        c->p = (uint8_t)((pull(c) & ~M6502_B) | M6502_U);
        i_delay = true;
        break;

    /* ---- jumps ---- */
    case 0x4C:
        c->pc = ea_abs(c);
        break;
    case 0x6C:
    {
        uint16_t ptr = ea_abs(c);
        uint8_t lo = rd(c, ptr);
        uint8_t hi = rd(c, (uint16_t)((ptr & 0xFF00) | ((ptr + 1) & 0x00FF)));   /* no carry: the NMOS bug */
        c->pc = (uint16_t)(lo | hi << 8);
        break;
    }
    case 0x20:
    {
        uint8_t lo = fetch(c);
        rd(c, (uint16_t)(0x100 | c->s));        /* dummy: the stack */
        push(c, (uint8_t)(c->pc >> 8));
        push(c, (uint8_t)c->pc);
        uint8_t hi = rd(c, c->pc);
        c->pc = (uint16_t)(lo | hi << 8);
        break;
    }
    case 0x60:
    {
        rd(c, c->pc);
        rd(c, (uint16_t)(0x100 | c->s));
        uint8_t lo = pull(c);
        uint8_t hi = pull(c);
        c->pc = (uint16_t)(lo | hi << 8);
        rd(c, c->pc);
        c->pc++;
        break;
    }
    case 0x40:
    {
        rd(c, c->pc);
        rd(c, (uint16_t)(0x100 | c->s));
        c->p = (uint8_t)((pull(c) & ~M6502_B) | M6502_U);
        uint8_t lo = pull(c);
        uint8_t hi = pull(c);
        c->pc = (uint16_t)(lo | hi << 8);
        break;
    }
    case 0x00:
        fetch(c);                               /* the signature byte */
        interrupt(c, 0xFFFE, true);
        break;

    /* ---- branches ---- */
    case 0x10: branch(c, !(c->p & M6502_N)); break;
    case 0x30: branch(c, (c->p & M6502_N) != 0); break;
    case 0x50: branch(c, !(c->p & M6502_V)); break;
    case 0x70: branch(c, (c->p & M6502_V) != 0); break;
    case 0x90: branch(c, !(c->p & M6502_C)); break;
    case 0xB0: branch(c, (c->p & M6502_C) != 0); break;
    case 0xD0: branch(c, !(c->p & M6502_Z)); break;
    case 0xF0: branch(c, (c->p & M6502_Z) != 0); break;

    case 0xEA: rd(c, c->pc); break;

    /* ---- undocumented: the combined read-modify-write ops ---- */
    case 0x07: case 0x17: case 0x0F: case 0x1F: case 0x1B: case 0x03: case 0x13:
    case 0x27: case 0x37: case 0x2F: case 0x3F: case 0x3B: case 0x23: case 0x33:
    case 0x47: case 0x57: case 0x4F: case 0x5F: case 0x5B: case 0x43: case 0x53:
    case 0x67: case 0x77: case 0x6F: case 0x7F: case 0x7B: case 0x63: case 0x73:
    case 0xC7: case 0xD7: case 0xCF: case 0xDF: case 0xDB: case 0xC3: case 0xD3:
    case 0xE7: case 0xF7: case 0xEF: case 0xFF: case 0xFB: case 0xE3: case 0xF3:
    {
        static const int modes[8] = {M_IZX, M_ZP, M_IMM, M_ABS, M_IZY, M_ZPX, M_ABY, M_ABX};
        int mode = modes[(op >> 2) & 7];
        ea = ea_of(c, mode, RMW);
        v = rd(c, ea);
        wr(c, ea, v);
        switch (op >> 5)
        {
        case 0: v = asl(c, v); c->a |= v; nz(c, c->a); break;           /* SLO */
        case 1: v = rol(c, v); c->a &= v; nz(c, c->a); break;           /* RLA */
        case 2: v = lsr(c, v); c->a ^= v; nz(c, c->a); break;           /* SRE */
        case 3: v = ror(c, v); adc(c, v); break;                        /* RRA */
        case 6: v = (uint8_t)(v - 1); cmp(c, c->a, v); break;           /* DCP */
        default: v = (uint8_t)(v + 1); sbc(c, v); break;                /* ISC */
        }
        wr(c, ea, v);
        break;
    }

    /* SAX, LAX */
    case 0x87: store(c, M_ZP, (uint8_t)(c->a & c->x)); break;
    case 0x97: store(c, M_ZPY, (uint8_t)(c->a & c->x)); break;
    case 0x8F: store(c, M_ABS, (uint8_t)(c->a & c->x)); break;
    case 0x83: store(c, M_IZX, (uint8_t)(c->a & c->x)); break;
    case 0xA7: c->a = c->x = load(c, M_ZP); nz(c, c->a); break;
    case 0xB7: c->a = c->x = load(c, M_ZPY); nz(c, c->a); break;
    case 0xAF: c->a = c->x = load(c, M_ABS); nz(c, c->a); break;
    case 0xBF: c->a = c->x = load(c, M_ABY); nz(c, c->a); break;
    case 0xA3: c->a = c->x = load(c, M_IZX); nz(c, c->a); break;
    case 0xB3: c->a = c->x = load(c, M_IZY); nz(c, c->a); break;

    /* the immediate oddities */
    case 0x0B: case 0x2B:                                               /* ANC */
        c->a &= load(c, M_IMM);
        nz(c, c->a);
        setf(c, M6502_C, c->a & 0x80);
        break;
    case 0x4B:                                                          /* ALR */
        c->a &= load(c, M_IMM);
        c->a = lsr(c, c->a);
        break;
    case 0x6B:                                                          /* ARR */
    {
        uint8_t t = (uint8_t)(c->a & load(c, M_IMM));
        bool cin = (c->p & M6502_C) != 0;
        uint8_t r = (uint8_t)((t >> 1) | (cin ? 0x80 : 0));
        if (c->p & M6502_D)
        {
            setf(c, M6502_N, cin);
            setf(c, M6502_Z, r == 0);
            setf(c, M6502_V, ((t ^ r) & 0x40) != 0);
            unsigned al = t & 0x0F, ah = t >> 4;
            if (al + (al & 1) > 5)
                r = (uint8_t)((r & 0xF0) | ((r + 6) & 0x0F));
            bool cout = ah + (ah & 1) > 5;
            setf(c, M6502_C, cout);
            if (cout)
                r = (uint8_t)(r + 0x60);
        }
        else
        {
            nz(c, r);
            setf(c, M6502_C, r & 0x40);
            setf(c, M6502_V, ((r >> 6) ^ (r >> 5)) & 1);
        }
        c->a = r;
        break;
    }
    case 0x8B:                                                          /* ANE */
        c->a = (uint8_t)((c->a | 0xEE) & c->x & load(c, M_IMM));
        nz(c, c->a);
        break;
    case 0xAB:                                                          /* LXA */
        c->a = c->x = (uint8_t)((c->a | 0xEE) & load(c, M_IMM));
        nz(c, c->a);
        break;
    case 0xCB:                                                          /* SBX */
    {
        uint8_t t = (uint8_t)(c->a & c->x);
        v = load(c, M_IMM);
        setf(c, M6502_C, t >= v);
        c->x = (uint8_t)(t - v);
        nz(c, c->x);
        break;
    }

    /* the unstable stores */
    case 0x93:                                                          /* SHA (zp),Y */
    {
        uint8_t zp = fetch(c);
        uint8_t lo = rd(c, zp);
        uint8_t hi = rd(c, (uint8_t)(zp + 1));
        sh_store(c, (uint16_t)(lo | hi << 8), c->y, (uint8_t)(c->a & c->x));
        break;
    }
    case 0x9F: sh_store(c, ea_abs(c), c->y, (uint8_t)(c->a & c->x)); break;   /* SHA abs,Y */
    case 0x9E: sh_store(c, ea_abs(c), c->y, c->x); break;                    /* SHX abs,Y */
    case 0x9C: sh_store(c, ea_abs(c), c->x, c->y); break;                    /* SHY abs,X */
    case 0x9B:                                                               /* TAS abs,Y */
        c->s = (uint8_t)(c->a & c->x);
        sh_store(c, ea_abs(c), c->y, c->s);
        break;
    case 0xBB:                                                               /* LAS abs,Y */
        v = (uint8_t)(load(c, M_ABY) & c->s);
        c->a = c->x = c->s = v;
        nz(c, v);
        break;

    /* the NOP family: the same cycles as the mode's read */
    case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA:
        rd(c, c->pc);
        break;
    case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2:
        load(c, M_IMM);
        break;
    case 0x04: case 0x44: case 0x64:
        load(c, M_ZP);
        break;
    case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4:
        load(c, M_ZPX);
        break;
    case 0x0C:
        load(c, M_ABS);
        break;
    case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC:
        load(c, M_ABX);
        break;

    /* JAM: the chip puts $FFFF/$FFFE on the bus and stops. */
    default:
        rd(c, c->pc);
        rd(c, 0xFFFF);
        rd(c, 0xFFFE);
        rd(c, 0xFFFE);
        for (int i = 0; i < 6; i++)
            rd(c, 0xFFFF);
        c->jammed = true;
        c->instrs++;
        return M6502_STEP_JAM;
    }

    /* the delayed I: CLI, SEI and PLP polled the line before the flag
     * changed. Cleared: one more instruction runs before an IRQ. Set with the
     * line already low: the IRQ is taken next all the same. */
    if (i_delay)
    {
        if ((p_before & M6502_I) && !(c->p & M6502_I))
            c->irq_skip = true;
        else if (!(p_before & M6502_I) && (c->p & M6502_I) && c->irq)
            c->irq_force = true;
    }
    c->instrs++;
    return M6502_STEP_INSTR;
}
