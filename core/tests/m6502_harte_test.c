/*
 * m6502_harte_test -- the 6502 against Tom Harte's SingleStepTests (MIT,
 * github.com/SingleStepTests/65x02, 6502/v1), cycle by cycle: every bus
 * access's address, data and direction, then the registers and the memory
 * the test names.
 *
 * usage: m6502_harte_test [file.bin]
 *   default core/tests/data/m6502_harte.bin (24 tests of every opcode,
 *   packed by tools/cpu/harte2bin.py); pass a full pack (10000 per opcode)
 *   to run the whole set.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "m6502.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef HARTE_DEFAULT
#define HARTE_DEFAULT "core/tests/data/m6502_harte.bin"
#endif

typedef struct {
    uint16_t pc;
    uint8_t s, a, x, y, p;
    int nram;
    uint16_t addr[64];
    uint8_t val[64];
} state_t;

typedef struct {
    uint16_t addr;
    uint8_t val, write;
} cyc_t;

static uint8_t s_mem[65536];
static cyc_t s_log[64];
static int s_nlog;
static bool s_overflow;

static uint8_t bus_read(void *ctx, uint16_t addr)
{
    (void)ctx;
    if (s_nlog < 64)
        s_log[s_nlog++] = (cyc_t){addr, s_mem[addr], 0};
    else
        s_overflow = true;
    return s_mem[addr];
}

static void bus_write(void *ctx, uint16_t addr, uint8_t val)
{
    (void)ctx;
    if (s_nlog < 64)
        s_log[s_nlog++] = (cyc_t){addr, val, 1};
    else
        s_overflow = true;
    s_mem[addr] = val;
}

static const uint8_t *s_p, *s_end;

static int u8(void)
{
    if (s_p >= s_end)
    {
        fprintf(stderr, "truncated pack\n");
        exit(2);
    }
    return *s_p++;
}

static int u16(void)
{
    int lo = u8();
    return lo | u8() << 8;
}

static void read_state(state_t *st)
{
    st->pc = (uint16_t)u16();
    st->s = (uint8_t)u8();
    st->a = (uint8_t)u8();
    st->x = (uint8_t)u8();
    st->y = (uint8_t)u8();
    st->p = (uint8_t)u8();
    st->nram = u8();
    for (int i = 0; i < st->nram; i++)
    {
        st->addr[i] = (uint16_t)u16();
        st->val[i] = (uint8_t)u8();
    }
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : HARTE_DEFAULT;
    FILE *f = fopen(path, "rb");
    if (!f)
    {
        perror(path);
        return 2;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)size);
    if (!buf || fread(buf, 1, (size_t)size, f) != (size_t)size)
    {
        fprintf(stderr, "%s: read failed\n", path);
        return 2;
    }
    fclose(f);
    if (size < 6 || memcmp(buf, "H6502\x01", 6))
    {
        fprintf(stderr, "%s: not a harte2bin pack\n", path);
        return 2;
    }
    s_p = buf + 6;
    s_end = buf + size;

    long tests = 0, failures = 0;
    int failed_op[256] = {0};
    while (s_p < s_end)
    {
        int op = u8();
        state_t in, out;
        read_state(&in);
        read_state(&out);
        int ncyc = u8();
        cyc_t want[64];
        for (int i = 0; i < ncyc; i++)
        {
            want[i].addr = (uint16_t)u16();
            want[i].val = (uint8_t)u8();
            want[i].write = (uint8_t)u8();
        }

        for (int i = 0; i < in.nram; i++)
            s_mem[in.addr[i]] = in.val[i];
        m6502_t cpu;
        m6502_init(&cpu, NULL, bus_read, bus_write);
        cpu.pc = in.pc;
        cpu.s = in.s;
        cpu.a = in.a;
        cpu.x = in.x;
        cpu.y = in.y;
        cpu.p = in.p;
        s_nlog = 0;
        s_overflow = false;
        m6502_step(&cpu);

        char why[160] = "";
        if (s_overflow || s_nlog != ncyc)
            snprintf(why, sizeof why, "%d cycles, want %d", s_nlog, ncyc);
        for (int i = 0; !why[0] && i < ncyc; i++)
            if (s_log[i].addr != want[i].addr || s_log[i].val != want[i].val ||
                s_log[i].write != want[i].write)
                snprintf(why, sizeof why, "cycle %d: %s $%04X=%02X, want %s $%04X=%02X", i,
                         s_log[i].write ? "W" : "R", s_log[i].addr, s_log[i].val,
                         want[i].write ? "W" : "R", want[i].addr, want[i].val);
        if (!why[0] && (cpu.pc != out.pc || cpu.s != out.s || cpu.a != out.a || cpu.x != out.x ||
                        cpu.y != out.y || cpu.p != out.p))
            snprintf(why, sizeof why,
                     "regs pc %04X s %02X a %02X x %02X y %02X p %02X, want %04X %02X %02X %02X %02X %02X",
                     cpu.pc, cpu.s, cpu.a, cpu.x, cpu.y, cpu.p, out.pc, out.s, out.a, out.x, out.y,
                     out.p);
        for (int i = 0; !why[0] && i < out.nram; i++)
            if (s_mem[out.addr[i]] != out.val[i])
                snprintf(why, sizeof why, "mem $%04X=%02X, want %02X", out.addr[i],
                         s_mem[out.addr[i]], out.val[i]);
        tests++;
        if (why[0])
        {
            failures++;
            if (failed_op[op]++ < 2)
                fprintf(stderr, "FAIL op %02X (in pc %04X a %02X x %02X y %02X p %02X): %s\n", op,
                        in.pc, in.a, in.x, in.y, in.p, why);
        }
        /* leave the memory clean for the next test */
        for (int i = 0; i < in.nram; i++)
            s_mem[in.addr[i]] = 0;
        for (int i = 0; i < out.nram; i++)
            s_mem[out.addr[i]] = 0;
        for (int i = 0; i < s_nlog; i++)
            s_mem[s_log[i].addr] = 0;
    }
    int bad = 0;
    for (int op = 0; op < 256; op++)
        bad += failed_op[op] != 0;
    printf("m6502_harte: %ld tests, %ld failed (%d opcodes)\n", tests, failures, bad);
    free(buf);
    return failures ? 1 : 0;
}
