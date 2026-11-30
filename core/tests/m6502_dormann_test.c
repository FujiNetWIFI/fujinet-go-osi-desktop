/*
 * m6502_dormann_test -- Klaus Dormann's 6502 functional test (GPL-3.0,
 * github.com/Klaus2m5/6502_65C02_functional_tests, bin_files/
 * 6502_functional_test.bin as published): every documented opcode and mode,
 * the flags, decimal mode and BRK/RTI. It loops on a JMP to itself: at $3469
 * when every test passed, anywhere else at the failing one.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "m6502.h"

#include <stdio.h>

#ifndef DORMANN_BIN
#define DORMANN_BIN "core/tests/data/6502_functional_test.bin"
#endif

static uint8_t s_mem[65536];

static uint8_t rd(void *ctx, uint16_t a)
{
    (void)ctx;
    return s_mem[a];
}

static void wr(void *ctx, uint16_t a, uint8_t v)
{
    (void)ctx;
    s_mem[a] = v;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : DORMANN_BIN;
    FILE *f = fopen(path, "rb");
    if (!f || fread(s_mem, 1, sizeof s_mem, f) != sizeof s_mem)
    {
        fprintf(stderr, "%s: cannot read the 64K image\n", path);
        return 2;
    }
    fclose(f);
    m6502_t cpu;
    m6502_init(&cpu, NULL, rd, wr);
    cpu.pc = 0x0400;
    for (long i = 0; i < 200000000L; i++)
    {
        uint16_t pc = cpu.pc;
        m6502_step(&cpu);
        if (cpu.pc == pc)
        {
            printf("m6502_dormann: trapped at $%04X after %llu instructions, %llu cycles\n", pc,
                   (unsigned long long)cpu.instrs, (unsigned long long)cpu.cycles);
            return pc == 0x3469 ? 0 : 1;
        }
    }
    printf("m6502_dormann: no trap\n");
    return 1;
}
