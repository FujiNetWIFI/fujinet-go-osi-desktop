/*
 * debug_test -- the debugger contract (core/include/osidebug.h) against a
 * running machine: attach stops it (before the machine exists, too), the CPU
 * view and its edits, every step kind, disassembly with labels and I/O
 * comments, breakpoints of every class (exec, read incl. dummy reads, write,
 * access) with conditions and `old`, stop reasons, the trace ring, search, the
 * gap-free memory map, symbols in every format, the I/O log, the video views
 * the Video tab draws, Save, the prompt and its completion, detach, a run to the
 * monitor's keyboard routine with a break there, and a power cycle with the
 * debugger attached.
 *
 * The machine is the host's (core/osi/host.h) on the console's own ROMs, with a
 * little program written into RAM through the engine; no card or a card whose
 * link is down, so no FujiNet is needed.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "debugger_internal.h"
#include "osimemtools.h"
#include "osividtab.h"

static int fails;
#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                        \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
            fails++;                                                           \
        }                                                                      \
    } while (0)

static osidebug *dbg;

static void sleep_ms(int msec)
{
    struct timespec tspec = { msec / 1000, (long)(msec % 1000) * 1000000L };
    nanosleep(&tspec, NULL);
}

/* Waits for a stop after `before`, up to ms. */
static int wait_stop(uint64_t before, int msec)
{
    for (int waited = 0; waited < msec; waited += 5)
    {
        if (osidebug_stop_serial(dbg) != before && osidebug_is_stopped(dbg))
            return 1;
        sleep_ms(5);
    }
    return 0;
}

static int still_running(int msec)
{
    sleep_ms(msec);
    return !osidebug_is_stopped(dbg);
}

static void reason(char *buf, size_t num, int *address)
{
    osidebug_stop_reason(dbg, buf, (int)num, address);
}

static osidebug_cpu cpu(void)
{
    osidebug_cpu info;
    osidebug_cpu_get(dbg, &info);
    return info;
}

static void poke(uint16_t addr, const uint8_t *bytes, int num)
{
    for (int idx = 0; idx < num; idx++)
        osidebug_write(dbg, OSI_SPACE_CPU, (uint32_t)(addr + idx), bytes[idx]);
}

static uint8_t peek(uint16_t addr)
{
    uint8_t value;
    osidebug_read(dbg, OSI_SPACE_CPU, addr, &value, 1);
    return value;
}

/* Resume and wait for the next stop. */
static int run_until_stop(int msec)
{
    const uint64_t before = osidebug_stop_serial(dbg);
    osidebug_resume(dbg);
    return wait_stop(before, msec);
}

#define ENTRY 0x0300
/* The program: a screen write, a JSR to a DEX/BNE loop, a RAM write and read. */
static const uint8_t k_prog[] = {
    0xA9, 0x41,             /* 0300 LDA #$41 */
    0x8D, 0x85, 0xD0,       /* 0302 STA $D085 */
    0xA2, 0x03,             /* 0305 LDX #$03 */
    0x20, 0x20, 0x03,       /* 0307 JSR $0320 */
    0x8E, 0x10, 0x02,       /* 030A STX $0210 */
    0xAD, 0x10, 0x02,       /* 030D LDA $0210 */
    0x4C, 0x10, 0x03,       /* 0310 JMP $0310 */
};
static const uint8_t k_sub[] = {
    0xCA,                   /* 0320 DEX */
    0xD0, 0xFD,             /* 0321 BNE $0320 */
    0xEA,                   /* 0323 NOP */
    0x60,                   /* 0324 RTS */
};
/* a store that makes a dummy read, then a spin */
static const uint8_t k_dummy[] = {
    0xA2, 0x01,             /* 0330 LDX #$01 */
    0x9D, 0xFF, 0x04,       /* 0332 STA $04FF,X : dummy read of $0400, write $0500 */
    0x4C, 0x35, 0x03,       /* 0335 JMP $0335 */
};
/* $D800 and the keyboard */
static const uint8_t k_io[] = {
    0xA9, 0x03,             /* 0340 LDA #$03 */
    0x8D, 0x00, 0xD8,       /* 0342 STA $D800 */
    0xAD, 0x00, 0xDF,       /* 0345 LDA $DF00 */
    0x4C, 0x48, 0x03,       /* 0348 JMP $0348 */
};
static const uint8_t k_jam[] = { 0x02 };

static void load_programs(void)
{
    poke(ENTRY, k_prog, sizeof k_prog);
    poke(0x0320, k_sub, sizeof k_sub);
    poke(0x0330, k_dummy, sizeof k_dummy);
    poke(0x0340, k_io, sizeof k_io);
    poke(0x0350, k_jam, sizeof k_jam);
}

static void set_pc(int pcval)
{
    osidebug_cpu_set(dbg, OSI_REG_PC, pcval);
}

static int start_host(int card, int has630)
{
    osi_host_opts_t opts;

    memset(&opts, 0, sizeof opts);
    opts.m.machine = OSI_MACHINE_C1P_SERIES2;
    opts.m.ram_kb = 8;
    opts.m.has630 = has630;
    opts.m.area = OSI_AREA_TV;
    opts.m.phosphor = OSI_PHOSPHOR_GREEN;
    opts.card = card != 0;
    opts.card_saved = C1P_SET_ALL;
    opts.boip_hostport = "127.0.0.1:1";       /* nothing listens: the link stays down */
    if (osi_host_start(&opts) != 0)
    {
        printf("FAIL: start: %s\n", osi_host_last_error());
        return -1;
    }
    return 0;
}

static void write_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "w");
    if (file)
    {
        fputs(text, file);
        fclose(file);
    }
}

/* A fresh folder for the files the test writes. Ubuntu's MinGW (msvcrt) has
 * no mkdtemp. */
static int make_temp_dir(char *dir, size_t size)
{
    const char *base = getenv("TMPDIR");
#ifdef _WIN32
    if (!base || !*base)
        base = getenv("TEMP");
#endif
    if (!base || !*base)
        base = "/tmp";
    for (int tries = 0; tries < 100; tries++)
    {
        snprintf(dir, size, "%s/osidbg-%ld-%d", base, (long)time(NULL), rand() % 100000 + tries);
#ifdef _WIN32
        if (mkdir(dir) == 0)
#else
        if (mkdir(dir, 0700) == 0)
#endif
            return 1;
    }
    return 0;
}

int main(void)
{
    char buf[512], text[256];
    int addr;
    uint64_t serial;
    osidebug_cpu regs, regs2;
    char dir[512];

    if (!make_temp_dir(dir, sizeof dir))
    {
        printf("FAIL: no temp directory\n");
        return 1;
    }

    /* ---- attach before there is a machine, then power it up ---- */
    dbg = osidebug_create();
    CHECK(dbg != NULL, "an engine");
    osidebug_attach(dbg);
    CHECK(osidebug_is_attached(dbg), "attached before the machine exists");
    CHECK(!osidebug_is_stopped(dbg), "not stopped: there is nothing to stop");
    osidebug_stop_reason(dbg, buf, sizeof buf, &addr);
    CHECK(!strcmp(buf, "running") && addr == -1, "running with no machine: %s", buf);
    if (start_host(0, 1) != 0)
        return 1;
    serial = osidebug_stop_serial(dbg);
    osidebug_power_up(dbg);
    CHECK(wait_stop(serial, 3000), "the new machine stops at its first instruction");
    reason(buf, sizeof buf, &addr);
    CHECK(!strncmp(buf, "stopped at $FF00", 16) && addr == 0xFF00, "stopped at the reset entry: %s (%04X)", buf, addr);
    regs = cpu();
    CHECK(regs.pc == 0xFF00 && regs.cpu_hz == 983040 && regs.machine == OSI_MACHINE_C1P_SERIES2, "CPU at reset: pc %04X hz %u",
          regs.pc, regs.cpu_hz);
    CHECK(regs.i && !regs.jammed && !regs.in_reset && regs.stack_n >= 0, "reset leaves I set");
    CHECK(osidebug_stop_serial(dbg) == serial + 1, "one stop, one serial");

    /* ---- registers and their edits ---- */
    load_programs();
    set_pc(ENTRY);
    osidebug_cpu_set(dbg, OSI_REG_A, 0x12);
    osidebug_cpu_set(dbg, OSI_REG_X, 0x34);
    osidebug_cpu_set(dbg, OSI_REG_Y, 0x56);
    osidebug_cpu_set(dbg, OSI_REG_S, 0xF0);
    osidebug_cpu_set(dbg, OSI_REG_C, 1);
    osidebug_cpu_set(dbg, OSI_REG_Z, 1);
    osidebug_cpu_set(dbg, OSI_REG_N, 1);
    osidebug_cpu_set(dbg, OSI_REG_D, 0);
    regs = cpu();
    CHECK(regs.pc == ENTRY && regs.a == 0x12 && regs.x == 0x34 && regs.y == 0x56 && regs.s == 0xF0, "registers set");
    CHECK(regs.c && regs.z && regs.n && !regs.d && (regs.p & 0x83) == 0x83, "flags set, P %02X", regs.p);
    CHECK(regs.stack_n == 0x0F || regs.stack_n == 8, "stack count %d", regs.stack_n);
    osidebug_cpu_set(dbg, OSI_REG_P, 0x24);
    regs = cpu();
    CHECK(regs.p == 0x24 && !regs.c && regs.i && !regs.n, "P set whole: %02X", regs.p);
    CHECK(!strcmp(osidebug_reg_name(OSI_REG_PC), "PC") && !strcmp(osidebug_reg_name(OSI_REG_N), "N"), "register names");
    osidebug_cpu_set(dbg, OSI_REG_S, 0x28);
    osidebug_cpu_set(dbg, OSI_REG_X, 0);

    /* ---- memory and its spaces ---- */
    CHECK(osidebug_space_size(dbg, OSI_SPACE_CPU) == 0x10000 && osidebug_space_size(dbg, OSI_SPACE_VRAM) == 0x400 &&
          osidebug_space_size(dbg, OSI_SPACE_COLOR) == 0x400 && osidebug_space_size(dbg, OSI_SPACE_CARD) == 0x6000,
          "space sizes");
    CHECK(!strcmp(osidebug_space_name(OSI_SPACE_CPU), "CPU") && !strcmp(osidebug_space_name(OSI_SPACE_CARD), "Card RAM"),
          "space names");
    CHECK(peek(ENTRY) == 0xA9 && peek(0x0302) == 0x8D, "the program is in RAM");
    {
        uint8_t rom[4];
        osidebug_write(dbg, OSI_SPACE_CPU, 0xFF00, 0x00);          /* ROM: ignored */
        osidebug_read(dbg, OSI_SPACE_CPU, 0xFF00, rom, 1);
        CHECK(rom[0] == 0xD8, "ROM is not writable (CLD at the reset entry)");
        osidebug_read(dbg, OSI_SPACE_CPU, 0xFFFE, rom, 2);
        CHECK(rom[0] == 0xC0 && rom[1] == 0x01, "the IRQ vector reads $01C0");
        osidebug_read(dbg, OSI_SPACE_CPU, 0xFFFC, rom, 2);
        CHECK(rom[0] == 0x00 && rom[1] == 0xFF, "the reset vector reads $FF00");
        osidebug_write(dbg, OSI_SPACE_VRAM, 0x85, 0x20);
        osidebug_read(dbg, OSI_SPACE_CPU, 0xD085, rom, 1);
        CHECK(rom[0] == 0x20, "VRAM is $D000 in CPU space");
        osidebug_write(dbg, OSI_SPACE_COLOR, 3, 0xF5);
        osidebug_read(dbg, OSI_SPACE_COLOR, 3, rom, 1);
        CHECK(rom[0] == 0x05, "the colour memory is 4 bits");
        osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0x1F);
        {
            osidebug_video vid;
            osidebug_video_get(dbg, &vid);
            CHECK(vid.d800 == 0x1F && vid.wide && vid.color_on && vid.dac_on && vid.cols == 64 && vid.rows == 16, "$D800 edited");
            osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0x00);
            osidebug_video_get(dbg, &vid);
            CHECK(vid.d800 == 0 && !vid.wide && vid.cols == 32 && vid.rows == 32 && vid.vis_cols == 24 && vid.vis_rows == 24 &&
                  vid.vis_col0 == 5 && vid.vis_row0 == 4, "back to 32 x 32, the TV's 24 x 24 from (5, 4)");
        }
        osidebug_read(dbg, OSI_SPACE_CPU, 0xFFFF, rom, 4);
        CHECK(rom[0] == 0x01 && rom[1] == 0xFF && rom[3] == 0xFF, "past $FFFF reads $FF: %02X %02X", rom[0], rom[1]);
    }

    /* ---- stepping ---- */
    serial = osidebug_stop_serial(dbg);
    osidebug_step(dbg);
    CHECK(wait_stop(serial, 2000), "step stops");
    reason(buf, sizeof buf, &addr);
    CHECK(!strcmp(buf, "step at $0302") && addr == 0x0302, "step reason: %s", buf);
    CHECK(cpu().a == 0x41 && cpu().pc == 0x0302, "LDA ran");
    serial = osidebug_stop_serial(dbg);
    osidebug_step_n(dbg, 2);
    CHECK(wait_stop(serial, 2000), "step 2 stops");
    CHECK(cpu().pc == 0x0307 && cpu().x == 3, "STA and LDX ran: pc %04X", cpu().pc);
    regs = cpu();
    serial = osidebug_stop_serial(dbg);
    osidebug_step_over(dbg);
    CHECK(wait_stop(serial, 2000), "step over stops");
    reason(buf, sizeof buf, &addr);
    regs2 = cpu();
    CHECK(regs2.pc == 0x030A && regs2.s == regs.s && regs2.x == 0, "stepped over the JSR: pc %04X s %02X x %d", regs2.pc, regs2.s, regs2.x);
    CHECK(!strncmp(buf, "step over at $030A", 18), "step over reason: %s", buf);
    {
        uint8_t cellval;
        osidebug_read(dbg, OSI_SPACE_VRAM, 0x85, &cellval, 1);
        CHECK(cellval == 0x41, "the screen got its 'A'");
    }
    /* over a plain instruction is a step */
    serial = osidebug_stop_serial(dbg);
    osidebug_step_over(dbg);
    CHECK(wait_stop(serial, 2000) && cpu().pc == 0x030D, "over a STX is a step");
    /* into the JSR, then out of it */
    set_pc(0x0307);
    osidebug_cpu_set(dbg, OSI_REG_S, 0x28);
    osidebug_cpu_set(dbg, OSI_REG_X, 3);
    serial = osidebug_stop_serial(dbg);
    osidebug_step(dbg);
    CHECK(wait_stop(serial, 2000) && cpu().pc == 0x0320 && cpu().s == 0x26, "stepped into the JSR");
    regs = cpu();
    CHECK(regs.stack_n >= 2 && regs.stack[0] == 0x09 && regs.stack[1] == 0x03, "the return address on the stack: %02X %02X",
          regs.stack[0], regs.stack[1]);
    serial = osidebug_stop_serial(dbg);
    osidebug_step_out(dbg);
    CHECK(wait_stop(serial, 2000), "step out stops");
    reason(buf, sizeof buf, &addr);
    CHECK(cpu().pc == 0x030A && cpu().s == 0x28 && !strncmp(buf, "step out at $030A", 17), "out of the routine: %04X %s",
          cpu().pc, buf);
    /* run to */
    set_pc(ENTRY);
    serial = osidebug_stop_serial(dbg);
    osidebug_run_to(dbg, 0x030D);
    CHECK(wait_stop(serial, 2000), "run to stops");
    reason(buf, sizeof buf, &addr);
    CHECK(cpu().pc == 0x030D && !strncmp(buf, "run to at $030D", 15), "run to: %s", buf);

    /* ---- the trace ring ---- */
    osidebug_trace_enable(dbg, 1);
    CHECK(osidebug_trace_enabled(dbg), "trace on");
    set_pc(ENTRY);
    osidebug_cpu_set(dbg, OSI_REG_A, 0);
    osidebug_cpu_set(dbg, OSI_REG_S, 0x28);
    serial = osidebug_stop_serial(dbg);
    osidebug_run_to(dbg, 0x0310);
    CHECK(wait_stop(serial, 2000), "run to the spin");
    {
        static osidebug_trace trbuf[100];
        int num = osidebug_trace_read(dbg, trbuf, 100), found = 0;

        CHECK(num >= 14 && osidebug_trace_count(dbg) == num, "the trace holds %d entries", num);
        CHECK(trbuf[0].pc == 0x0310, "newest first: %04X", trbuf[0].pc);
        for (int idx = 0; idx < num; idx++)
            if (trbuf[idx].pc == 0x0307)
            {
                char line[160];
                osidebug_trace_format(&trbuf[idx], line, sizeof line);
                CHECK(trbuf[idx].len == 3 && trbuf[idx].bytes[0] == 0x20 && trbuf[idx].bytes[1] == 0x20 && trbuf[idx].bytes[2] == 0x03 &&
                      trbuf[idx].x == 3 && trbuf[idx].a == 0x41, "the JSR's entry");
                CHECK(!strncmp(line, "0307  20 20 03  JSR   $0320", 27) && strstr(line, "A=41 X=03 Y=") &&
                      strstr(line, "S=28"), "trace line: %s", line);
                found = 1;
            }
        CHECK(found, "the JSR is in the trace");
        num = 0;
        for (int idx = 0; idx < osidebug_trace_count(dbg) && idx < 100; idx++)
            num += osidebug_trace_match(&trbuf[idx], OSIDEBUG_TRACE_BRANCHES, 0, 0);
        CHECK(num >= 5, "branches (JSR, BNE x3, RTS, JMP): %d", num);
    }
    osidebug_trace_clear(dbg);
    CHECK(osidebug_trace_count(dbg) == 0, "trace cleared");
    osidebug_trace_enable(dbg, 0);

    /* ---- exec breakpoints ---- */
    CHECK(osidebug_breakpoint_add(dbg, 3, 0x300, 0x300, NULL) == -1 && osidebug_breakpoint_add(dbg, 0, 0, 0, NULL) == -1,
          "bad types refused");
    CHECK(osidebug_breakpoint_add(dbg, OSIDEBUG_BP_EXEC, 0x305, 0x305, "a ==") == -1, "a bad condition refused");
    {
        int bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_EXEC, 0x0305, 0x0305, "a == $41 && x == 0");
        osidebug_breakpoint list[8];
        CHECK(bpid > 0, "exec breakpoint added");
        CHECK(osidebug_breakpoint_check(dbg, 0x0305) && !osidebug_breakpoint_check(dbg, 0x0306), "bp map");
        set_pc(ENTRY);
        osidebug_cpu_set(dbg, OSI_REG_X, 0);
        CHECK(run_until_stop(2000), "the exec breakpoint hits");
        reason(buf, sizeof buf, &addr);
        CHECK(!strcmp(buf, "breakpoint: exec $0305") && addr == 0x0305, "exec reason: %s", buf);
        CHECK(osidebug_breakpoint_list(dbg, list, 8) == 1 && list[0].hits == 1 && list[0].type == OSIDEBUG_BP_EXEC &&
              list[0].enabled, "hit counted");
        /* a false condition does not stop: the program runs on to the spin */
        osidebug_cpu_set(dbg, OSI_REG_A, 0);
        set_pc(ENTRY);
        osidebug_cpu_set(dbg, OSI_REG_X, 1);
        osidebug_resume(dbg);
        CHECK(still_running(300), "a false condition does not stop (A is reloaded to $41, X is 3...)");
        if (!osidebug_is_stopped(dbg))
            osidebug_stop(dbg);
        sleep_ms(50);
        osidebug_breakpoint_enable(dbg, bpid, 0);
        {
            osidebug_line lines[4];
            int pcl;
            osidebug_disassemble(dbg, 0x0305, lines, 1, &pcl);
            CHECK(!lines[0].has_breakpoint && lines[0].bp_disabled, "a disabled bp shows grey");
        }
        osidebug_breakpoint_enable(dbg, bpid, 1);
        osidebug_breakpoint_remove(dbg, bpid);
        CHECK(!osidebug_breakpoint_check(dbg, 0x0305), "removed");
    }
    CHECK(osidebug_breakpoint_toggle(dbg, 0x0400) == 1 && osidebug_breakpoint_check(dbg, 0x0400), "toggle on");
    CHECK(osidebug_breakpoint_toggle(dbg, 0x0400) == 0 && !osidebug_breakpoint_check(dbg, 0x0400), "toggle off");
    {
        /* reversed bounds swap */
        osidebug_breakpoint list[4];
        int bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_EXEC, 0x0330, 0x0320, NULL);
        CHECK(bpid > 0 && osidebug_breakpoint_list(dbg, list, 4) == 1 && list[0].start == 0x0320 && list[0].end == 0x0330,
              "a reversed range swaps");
        osidebug_breakpoint_clear(dbg);
        CHECK(osidebug_breakpoint_list(dbg, list, 4) == 0, "cleared");
    }

    /* ---- write breakpoints and `old` ---- */
    if (!osidebug_is_stopped(dbg))
        osidebug_stop(dbg), sleep_ms(100);
    osidebug_write(dbg, OSI_SPACE_VRAM, 0x85, 0x20);
    {
        int bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_WRITE, 0xD085, 0xD085, "value != old");
        osidebug_breakpoint list[4];
        CHECK(bpid > 0, "write breakpoint added");
        set_pc(ENTRY);
        CHECK(run_until_stop(2000), "the write breakpoint hits");
        reason(buf, sizeof buf, &addr);
        CHECK(!strcmp(buf, "wrote $D085 = $41 (was $20) at $0302") && addr == 0x0305, "write reason: %s (%04X)", buf, addr);
        osidebug_breakpoint_list(dbg, list, 4);
        CHECK(list[0].hits == 1, "one hit");
        /* the same value again: `value != old` is false */
        set_pc(ENTRY);
        osidebug_resume(dbg);
        CHECK(still_running(300), "a write of the same value does not stop");
        osidebug_stop(dbg);
        sleep_ms(100);
        CHECK(osidebug_is_stopped(dbg), "stop breaks in");
        reason(buf, sizeof buf, &addr);
        CHECK(!strncmp(buf, "stopped at $", 12), "stop reason: %s", buf);
        osidebug_breakpoint_clear_hits(dbg);
        osidebug_breakpoint_list(dbg, list, 4);
        CHECK(list[0].hits == 0, "hits cleared");
        osidebug_breakpoint_remove(dbg, bpid);
    }
    /* write range, with a changed value: old comes from a store of the program's own */
    {
        int bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_WRITE, 0x0200, 0x02FF, "old == 7 && value == 0 && addr == $0210");
        CHECK(bpid > 0, "write range with old/value/addr");
        osidebug_write(dbg, OSI_SPACE_CPU, 0x0210, 7);
        set_pc(ENTRY);
        CHECK(run_until_stop(2000), "the range breakpoint hits at STX $0210");
        reason(buf, sizeof buf, &addr);
        CHECK(!strcmp(buf, "wrote $0210 = $00 (was $07) at $030A"), "reason: %s", buf);
        osidebug_breakpoint_remove(dbg, bpid);
    }

    /* ---- read and access breakpoints, dummy reads, opcode fetches ---- */
    {
        int bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_READ, 0x0210, 0x0210, NULL);
        osidebug_write(dbg, OSI_SPACE_CPU, 0x0210, 0x00);
        set_pc(0x030A);
        osidebug_cpu_set(dbg, OSI_REG_X, 0);
        CHECK(run_until_stop(2000), "the read breakpoint hits at LDA $0210");
        reason(buf, sizeof buf, &addr);
        CHECK(!strcmp(buf, "read $0210 = $00 at $030D"), "read reason: %s", buf);
        osidebug_breakpoint_remove(dbg, bpid);
    }
    {
        int bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_ACCESS, 0x0210, 0x0210, NULL);
        osidebug_breakpoint list[2];
        osidebug_breakpoint_list(dbg, list, 2);
        CHECK(list[0].type == OSIDEBUG_BP_ACCESS, "an access entry");
        set_pc(0x030A);
        CHECK(run_until_stop(2000), "access stops at the write");
        reason(buf, sizeof buf, &addr);
        CHECK(!strncmp(buf, "wrote $0210 = $00 (was $00) at $030A", 36), "first the write: %s", buf);
        CHECK(run_until_stop(2000), "and at the read");
        reason(buf, sizeof buf, &addr);
        CHECK(!strcmp(buf, "read $0210 = $00 at $030D"), "then the read: %s", buf);
        osidebug_breakpoint_remove(dbg, bpid);
    }
    {
        /* the 6502's dummy read: STA $04FF,X reads $0400 before it writes $0500 */
        int bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_READ, 0x0400, 0x0400, NULL);
        osidebug_write(dbg, OSI_SPACE_CPU, 0x0400, 0x5A);
        set_pc(0x0330);
        CHECK(run_until_stop(2000), "the dummy read hits a read breakpoint");
        reason(buf, sizeof buf, &addr);
        CHECK(!strcmp(buf, "read $0400 = $5A at $0332"), "dummy read reason: %s", buf);
        osidebug_breakpoint_remove(dbg, bpid);
    }
    {
        /* an opcode fetch is not a read: the spin loop's JMP at $0310 is only
         * fetched (its operand bytes at $0311-$0312 are reads) */
        int bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_READ, 0x0310, 0x0310, NULL);
        set_pc(ENTRY);
        osidebug_cpu_set(dbg, OSI_REG_X, 0);
        osidebug_resume(dbg);
        CHECK(still_running(300), "fetching an opcode is not a read");
        osidebug_stop(dbg);
        sleep_ms(100);
        CHECK(osidebug_is_stopped(dbg), "stopped again");
        osidebug_breakpoint_remove(dbg, bpid);
        bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_READ, 0x0311, 0x0312, NULL);
        set_pc(ENTRY);
        osidebug_resume(dbg);
        CHECK(wait_stop(osidebug_stop_serial(dbg), 2000), "but its operand bytes are");
        reason(buf, sizeof buf, &addr);
        CHECK(!strncmp(buf, "read $0311 = $10 at $0310", 25), "operand read reason: %s", buf);
        osidebug_breakpoint_remove(dbg, bpid);
    }

    /* ---- memory search and the memory map ---- */
    {
        uint8_t pat[] = { 0xA9, 0x41, 0x8D, 0x85, 0xD0 };
        uint32_t hits[8], next;
        int num = osidebug_search(dbg, OSI_SPACE_CPU, pat, 5, 0xFF, 0, 0, 0xFFFF, hits, 8);
        CHECK(num == 1 && hits[0] == ENTRY, "search found the program: %d", num);
        CHECK(osidebug_search_next(dbg, OSI_SPACE_CPU, pat, 5, 0xFF, 0, 0x0400, 0, &next) == 1 && next == ENTRY,
              "search next wraps around");
        CHECK(osidebug_search_next(dbg, OSI_SPACE_CPU, pat, 5, 0xFF, 0, ENTRY, 1, &next) == 1 && next == ENTRY,
              "search backwards wraps too");
        num = osidebug_search(dbg, OSI_SPACE_CPU, (const uint8_t *)"d/c/w/m", 7, 0xFF, OSIDEBUG_SEARCH_NOCASE, 0xF800,
                            0xFFFF, hits, 8);
        CHECK(num == 1 && hits[0] == 0xFF5F, "the monitor's menu text: %d %04X", num, num ? hits[0] : 0);
        pat[0] = 0x41;
        num = osidebug_search(dbg, OSI_SPACE_VRAM, pat, 1, 0xFF, 0, 0, 0x3FF, hits, 8);
        CHECK(num >= 1 && hits[0] == 0x85, "search in the screen memory: %d", num);
        CHECK(osidebug_search(dbg, OSI_SPACE_CPU, pat, 1, 0xFF, 0, 0, 0xFFFF, hits, 0) == -1, "no room: -1");
    }
    {
        osidebug_region map[40];
        int num = osidebug_memory_map(dbg, map, 40), named = 0;
        unsigned expect = 0;
        CHECK(num > 5 && num < 32, "the map has %d regions (under 32)", num);
        for (int idx = 0; idx < num; idx++)
        {
            CHECK(map[idx].low == expect && map[idx].high >= map[idx].low, "gap-free at %04X: %04X-%04X", expect, map[idx].low,
                  map[idx].high);
            expect = (unsigned)map[idx].high + 1;
            if (!strcmp(map[idx].name, "RAM 8K") && map[idx].low == 0 && map[idx].high == 0x1FFF && map[idx].writable)
                named |= 1;
            if (!strcmp(map[idx].name, "BASIC") && map[idx].low == 0xA000 && map[idx].high == 0xBFFF && !map[idx].writable)
                named |= 2;
            if (!strcmp(map[idx].name, "SYN600") && map[idx].low == 0xF800 && map[idx].high == 0xFFFF)
                named |= 4;
            if (!strcmp(map[idx].name, "screen") && map[idx].low == 0xD000 && map[idx].high == 0xD3FF)
                named |= 8;
            if (!strcmp(map[idx].name, "keyboard") && map[idx].low == 0xDF00 && map[idx].high == 0xDF00)
                named |= 16;
            if (!strcmp(map[idx].name, "colour (630)") && map[idx].low == 0xD400 && map[idx].high == 0xD7FF)
                named |= 32;
            if (!strcmp(map[idx].name, "open bus (no card)") && map[idx].low == 0x2000 && map[idx].high == 0x7FFF)
                named |= 64;
            if (!strcmp(map[idx].name, "cassette ACIA") && map[idx].low == 0xF000 && map[idx].high == 0xF001)
                named |= 128;
        }
        CHECK(expect == 0x10000, "the map ends at $FFFF");
        CHECK(named == 255, "named regions %02X", named);
        CHECK(osidebug_memory_map(dbg, map, 3) == 3, "the map honours max");
        {
            char name[64];
            CHECK(osimem_region_name(map, 3, 0x0100, name, sizeof name) > 0 && !strcmp(name, "RAM 8K"), "region name lookup");
        }
    }

    /* ---- symbols ---- */
    {
        char path[300], msg[200];
        int num;
        osidebug_line lines[6];
        int pcl;

        CHECK(osidebug_label_address(dbg, "KBD") == 0xDF00 && osidebug_label_address(dbg, "kbd") == 0xDF00, "KBD, any case");
        CHECK(osidebug_label_address(dbg, "INPUTC") == 0xFD00 && osidebug_label_address(dbg, "RESET") == 0xFF00 &&
              osidebug_label_address(dbg, "DISKBOOT") == 0xFC00 && osidebug_label_address(dbg, "MONITOR") == 0xFE00 &&
              osidebug_label_address(dbg, "OUTCH") == 0xBF2D && osidebug_label_address(dbg, "BASIC_COLD") == 0xBD11,
              "built-in entry points");
        CHECK(osidebug_label_address(dbg, "CTRL") == 0xD800 && osidebug_label_address(dbg, "SCREEN") == 0xD000 &&
              osidebug_label_address(dbg, "COLOR") == 0xD400 && osidebug_label_address(dbg, "TAPE_SR") == 0xF000 &&
              osidebug_label_address(dbg, "TAPE_DR") == 0xF001 && osidebug_label_address(dbg, "TONE") == 0xF7C0 &&
              osidebug_label_address(dbg, "CTL630") == 0xF7E0 && osidebug_label_address(dbg, "FLOPIN") == 0xC000 &&
              osidebug_label_address(dbg, "FLOPOT") == 0xC002 && osidebug_label_address(dbg, "DISK_SR") == 0xC010 &&
              osidebug_label_address(dbg, "DISK_DR") == 0xC011 && osidebug_label_address(dbg, "PIPE_GETC") == 0xC200 &&
              osidebug_label_address(dbg, "PIPE_STATUS") == 0xC201 && osidebug_label_address(dbg, "PIPE_TICK") == 0xC202,
              "built-in I/O names");
        CHECK(osidebug_label_address(dbg, "nonesuch") == -1, "unknown label");
        osidebug_address_label(dbg, 0xFD00, text, sizeof text);
        CHECK(!strcmp(text, "INPUTC"), "address to label: %s", text);
        num = osidebug_symbols_count(dbg);
        CHECK(num > 40, "%d built-in symbols", num);

        snprintf(path, sizeof path, "%s/prog.lbl", dir);
        write_file(path, "al C:000300 .start\nal 000320 .delay\nal C:0330 .dummy\n");
        CHECK(osidebug_load_symbols(dbg, path, msg, sizeof msg) == 3, "ld65 -Ln labels: %s", msg);
        CHECK(osidebug_label_address(dbg, "start") == 0x300 && osidebug_label_address(dbg, "delay") == 0x320 &&
              osidebug_label_address(dbg, "dummy") == 0x330, "labels resolve");
        snprintf(path, sizeof path, "%s/prog.map", dir);
        write_file(path,
                   "Modules list:\n-------------\nprog.o:\n    CODE              Offs=000000  Size=000010  Align=00001\n\n\n"
                   "Exports list by name:\n---------------------\n"
                   "mapone                    000340 RLA    maptwo                    000350 RLA\n"
                   "mapthree                  000360 REA    \n\n"
                   "Exports list by value:\n----------------------\nmapone 000340 RLA\n");
        CHECK(osidebug_load_symbols(dbg, path, msg, sizeof msg) == 3, "ld65 map exports: %s", msg);
        CHECK(osidebug_label_address(dbg, "mapone") == 0x340 && osidebug_label_address(dbg, "maptwo") == 0x350 &&
              osidebug_label_address(dbg, "mapthree") == 0x360, "map exports resolve");
        snprintf(path, sizeof path, "%s/plain.sym", dir);
        write_file(path, "0370 plainone\n$0380 plaintwo\n");
        CHECK(osidebug_load_symbols(dbg, path, msg, sizeof msg) == 2 && osidebug_label_address(dbg, "plaintwo") == 0x380,
              "a plain list: %s", msg);
        CHECK(osidebug_load_symbols(dbg, "/nonexistent/x.lbl", msg, sizeof msg) == -1, "a missing file");
        CHECK(osidebug_load_symbols(dbg, NULL, msg, sizeof msg) == -1, "no path");
        CHECK(osidebug_symbols_count(dbg) == num + 8, "eight labels loaded");
        {
            int idx[16];
            uint16_t adr;
            char name[64];
            int bank;
            int mach = osidebug_symbols_filter(dbg, "plain", idx, 16);
            CHECK(mach == 2 && osidebug_symbols_get(dbg, idx[0], &adr, name, sizeof name, &bank) && adr == 0x370 &&
                  !strcmp(name, "plainone"), "symbols filter, sorted by address: %d", mach);
        }
        osidebug_disassemble(dbg, 0x0300, lines, 6, &pcl);
        CHECK(!strcmp(lines[0].label, "start") && !strcmp(lines[0].disasm, "LDA   #$41") && !strcmp(lines[0].bytes, "A9 41") &&
              lines[0].length == 2, "line 0: %s %s %s", lines[0].label, lines[0].disasm, lines[0].bytes);
        CHECK(!strcmp(lines[1].disasm, "STA   $D085") && lines[1].length == 3 && !strcmp(lines[1].bytes, "8D 85 D0"), "STA line: %s",
              lines[1].disasm);
        CHECK(!strcmp(lines[3].disasm, "JSR   $0320") && !strcmp(lines[3].comment, "delay"), "JSR comment: %s", lines[3].comment);
        CHECK(pcl >= -1, "pc line");
        osidebug_disassemble(dbg, 0x0345, lines, 1, &pcl);
        CHECK(!strcmp(lines[0].disasm, "LDA   $DF00") && !strcmp(lines[0].comment, "I/O: keyboard"), "I/O comment: %s", lines[0].comment);
        osidebug_disassemble(dbg, 0x0321, lines, 1, &pcl);
        CHECK(!strcmp(lines[0].disasm, "BNE   $0320"), "branch: %s", lines[0].disasm);
        osidebug_disassemble(dbg, 0x0350, lines, 1, &pcl);
        CHECK(!strcmp(lines[0].disasm, "*JAM"), "JAM: %s", lines[0].disasm);
        {
            uint8_t lax[] = { 0xA7, 0x20 };
            poke(0x0500, lax, 2);
            osidebug_disassemble(dbg, 0x0500, lines, 1, &pcl);
            CHECK(!strcmp(lines[0].disasm, "*LAX  $20"), "undocumented opcodes are starred: %s", lines[0].disasm);
        }
        CHECK(osidebug_row_address(dbg, 0x0305, -1) == 0x0302 && osidebug_row_address(dbg, 0x0305, -2) == 0x0300 &&
              osidebug_row_address(dbg, 0x0300, 2) == 0x0305, "row addresses");
        CHECK(osidebug_set_label(dbg, 0x0310, "spin") == 0 && osidebug_label_address(dbg, "spin") == 0x310, "set label");
        osidebug_set_label(dbg, 0x0310, "");
        CHECK(osidebug_label_address(dbg, "spin") == -1, "label removed");
        osidebug_clear_symbols(dbg);
        CHECK(osidebug_label_address(dbg, "start") == -1 && osidebug_label_address(dbg, "KBD") == 0xDF00 &&
              osidebug_symbols_count(dbg) == num, "clear drops the loaded labels, keeps the built-ins");
    }

    /* ---- the I/O log, the keyboard and $D800 ---- */
    {
        osidebug_io_event evts[64];
        osidebug_io iost;
        osidebug_video vid;
        int num, saw_ctrl = 0, saw_kbd = 0;

        osidebug_io_events_clear(dbg);
        CHECK(osidebug_io_events(dbg, evts, 64) == 0, "log cleared");
        set_pc(0x0340);
        CHECK(run_until_stop(100) == 0, "(running)");
        sleep_ms(200);
        osidebug_stop(dbg);
        sleep_ms(100);
        num = osidebug_io_events(dbg, evts, 64);
        for (int idx = 0; idx < num; idx++)
        {
            if (evts[idx].addr == 0xD800 && evts[idx].is_write && evts[idx].value == 0x03 && evts[idx].pc == 0x0342)
                saw_ctrl = 1;
            if (evts[idx].addr == 0xDF00 && !evts[idx].is_write && evts[idx].pc == 0x0345)
                saw_kbd = 1;
        }
        CHECK(saw_ctrl && saw_kbd, "the $D800 write and the keyboard read are logged (%d events)", num);
        osidebug_video_get(dbg, &vid);
        CHECK(vid.d800 == 0x03 && vid.wide && vid.color_on, "$D800 = $03: 64 x 16, colour");
        osidebug_io_get(dbg, &iost);
        CHECK(iost.reads_as == 0xFF && !iost.break_held && iost.baud == 0 && !iost.shift_lock, "the keyboard idles (the ACIA is in master reset: the monitor has not run) at $FF: reads %02X break %d baud %d lock %d", iost.reads_as, iost.break_held, iost.baud, iost.shift_lock);
        osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0);
        {
            char tbuf[256];
            osidebug_command(dbg, "keys", tbuf, sizeof tbuf);
            CHECK(strstr(tbuf, "row select $") != NULL && strstr(tbuf, "reads as $FF"), "keys text: %s", tbuf);
        }
    }

    /* ---- video: views, hit test, cells, the write log ---- */
    {
        static uint32_t pixels[OSIDEBUG_VIEW_MAX_PIXELS * 4];
        int wid, hgt;
        osidebug_cell cell;
        osidebug_screen_write wrlog[64];
        osidebug_screen_filter filt = { 0xD000, 0xD7FF, 0, 0 };
        int num;

        CHECK(osidebug_video_view(dbg, OSIDEBUG_VIEW_FRAME, 0, 1, NULL, 0, &wid, &hgt) && wid == 384 && hgt == 192, "frame size");
        CHECK(osidebug_video_view(dbg, OSIDEBUG_VIEW_RASTER, 0, 1, NULL, 0, &wid, &hgt) && wid == 512 && hgt == 256, "raster size");
        CHECK(osidebug_video_view(dbg, OSIDEBUG_VIEW_BEAM, 0, 2, NULL, 0, &wid, &hgt) && wid == 1024 && hgt == 512, "beam size x2");
        CHECK(osidebug_video_view(dbg, OSIDEBUG_VIEW_CELLS, 0, 1, NULL, 0, &wid, &hgt) && wid == 512 && hgt == 512, "cells size");
        CHECK(osidebug_video_view(dbg, OSIDEBUG_VIEW_COLORS, 0, 1, NULL, 0, &wid, &hgt) && wid == 512 && hgt == 512, "colours size");
        CHECK(osidebug_video_view(dbg, OSIDEBUG_VIEW_CHARSET, 0, 3, NULL, 0, &wid, &hgt) && wid == 768 && hgt == 768, "charset size x3");
        CHECK(osidebug_video_view(dbg, 99, 0, 1, NULL, 0, &wid, &hgt) == 0, "no such view");
        CHECK(osidebug_video_view(dbg, OSIDEBUG_VIEW_RASTER, 0, 1, pixels, 100, &wid, &hgt) == 0, "a short buffer is refused");
        CHECK(osidebug_video_view(dbg, OSIDEBUG_VIEW_FRAME, OSIDEBUG_F_GRID | OSIDEBUG_F_BEAM | OSIDEBUG_F_HEAT, 2, pixels,
                                  OSIDEBUG_VIEW_MAX_PIXELS * 4, &wid, &hgt) && wid == 768 && hgt == 384, "frame drawn x2");
        /* the pictures are of the last finished frame, in its mode */
        osidebug_write(dbg, OSI_SPACE_CPU, 0xD800, 0);
        serial = osidebug_stop_serial(dbg);
        osidebug_frame(dbg, 1);
        CHECK(wait_stop(serial, 3000), "a frame in the new mode");
        {
            int row = -1, col = -1;
            CHECK(osidebug_video_hit(dbg, OSIDEBUG_VIEW_FRAME, 0, 0, 1, &row, &col) == 4 * 32 + 5 && row == 4 && col == 5,
                  "the frame's first pixel is cell (4, 5)");
            CHECK(osidebug_video_hit(dbg, OSIDEBUG_VIEW_FRAME, 16 * 2, 8 * 2, 2, &row, &col) == 5 * 32 + 6 && row == 5 &&
                  col == 6, "one cell in, at x2");
            CHECK(osidebug_video_hit(dbg, OSIDEBUG_VIEW_FRAME, 384, 0, 1, &row, &col) == -1, "off the frame");
            CHECK(osidebug_video_hit(dbg, OSIDEBUG_VIEW_RASTER, 511, 255, 1, &row, &col) == 31 * 32 + 31 && row == 31 && col == 31,
                  "the raster's last cell");
            CHECK(osidebug_video_hit(dbg, OSIDEBUG_VIEW_CELLS, 17, 33, 1, &row, &col) == 2 * 32 + 1 && row == 2 && col == 1,
                  "cells view: 16 x 16 per cell");
            CHECK(osidebug_video_hit(dbg, OSIDEBUG_VIEW_CHARSET, 17, 0, 1, &row, &col) == 1 && row == 0 && col == 1,
                  "charset glyph 1");
            CHECK(osidebug_video_hit(dbg, OSIDEBUG_VIEW_CHARSET, 255, 255, 1, &row, &col) == 255, "charset glyph 255");
            CHECK(osidebug_video_hit(dbg, OSIDEBUG_VIEW_CHARSET, 256, 0, 1, &row, &col) == -1, "off the charset");
        }
        /* run the screen program so the write log has something */
        osidebug_screen_writes_clear(dbg);
        osidebug_write(dbg, OSI_SPACE_VRAM, 0x85, 0x20);
        set_pc(ENTRY);
        osidebug_cpu_set(dbg, OSI_REG_S, 0x28);
        {
            int bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_EXEC, 0x0310, 0x0310, NULL);
            CHECK(run_until_stop(2000), "the program reaches its spin");
            osidebug_breakpoint_remove(dbg, bpid);
        }
        num = osidebug_screen_writes(dbg, &filt, wrlog, 64);
        CHECK(num >= 1 && wrlog[num - 1].addr == 0xD085 && wrlog[num - 1].value == 0x41 && wrlog[num - 1].old == 0x20 && wrlog[num - 1].pc == 0x0302,
              "the screen write log: %d entries, last %04X=%02X was %02X pc %04X", num, num ? wrlog[num - 1].addr : 0,
              num ? wrlog[num - 1].value : 0, num ? wrlog[num - 1].old : 0, num ? wrlog[num - 1].pc : 0);
        filt.changes_only = 1;
        CHECK(osidebug_screen_writes(dbg, &filt, wrlog, 64) >= 1, "changes only");
        filt.changes_only = 0;
        filt.low = 0xD400;
        CHECK(osidebug_screen_writes(dbg, &filt, wrlog, 64) == 0, "none in the colour memory");
        osidebug_screen_writes_clear(dbg);
        CHECK(osidebug_screen_writes(dbg, NULL, wrlog, 64) == 0, "log cleared");

        CHECK(osidebug_cell_get(dbg, 4, 5, &cell) == 0 && cell.addr == 0xD085 && cell.code == 0x41 && cell.visible &&
              cell.writes >= 1 && cell.last_pc == 0x0302 && cell.last_old == 0x20, "cell (4, 5): code %02X writes %u pc %d",
              cell.code, cell.writes, cell.last_pc);
        CHECK(cell.color >= 0 && cell.fg != cell.bg, "a 630 is fitted: colour %d", cell.color);
        CHECK(osidebug_cell_get(dbg, 0, 0, &cell) == 0 && !cell.visible, "(0, 0) is off the TV");
        CHECK(osidebug_cell_get(dbg, 32, 0, &cell) != 0 && osidebug_cell_get(dbg, 0, 32, &cell) != 0, "off the grid");
        {
            uint32_t swatch = osidebug_color_rgb(2, 1);
            CHECK(!strcmp(osidebug_color_name(0), "white") && !strcmp(osidebug_color_name(2), "red") &&
                  !strcmp(osidebug_color_name(3), "inverse red"), "colour names");
            CHECK((swatch >> 24) == 0xFF && ((swatch >> 16) & 0xFF) > ((swatch >> 8) & 0xFF) && ((swatch >> 8) & 0xFF) == (swatch & 0xFF),
                  "red's foreground is red: %08X", swatch);
            CHECK(osidebug_color_rgb(3, 1) == osidebug_color_rgb(2, 0) && osidebug_color_rgb(3, 0) == osidebug_color_rgb(2, 1),
                  "inverse swaps fore and back");
        }
    }

    /* ---- the card (none here), the prompt, Save ---- */
    {
        osidebug_card crd;
        char out[8192], msg[200], path[300];
        struct stat finfo;

        osidebug_card_get(dbg, &crd);
        CHECK(!crd.present, "no card in this run");
        osidebug_card_info(dbg, out, sizeof out);
        CHECK(!strcmp(out, "No FujiNet card"), "card info: %s", out);

        osidebug_command(dbg, "help", out, sizeof out);
        CHECK(strstr(out, "step [n]") && strstr(out, "bpr") && strstr(out, "save"), "help lists the commands");
        osidebug_command(dbg, "print $D085 + 1", out, sizeof out);
        CHECK(!strncmp(out, "$D086", 5), "print: %s", out);
        osidebug_command(dbg, "print [$D085]", out, sizeof out);
        CHECK(!strncmp(out, "$41", 3), "[addr]: %s", out);
        osidebug_command(dbg, "print w[$FFFC]", out, sizeof out);
        CHECK(!strncmp(out, "$FF00", 5), "w[addr]: %s", out);
        osidebug_command(dbg, "print cpu[$FD00] + vram[$85] + color[3]", out, sizeof out);
        CHECK(strstr(out, "$") && !strstr(out, "error"), "spaces in expressions: %s", out);
        osidebug_command(dbg, "print D000h", out, sizeof out);
        CHECK(!strncmp(out, "$D000", 5), "D000h: %s", out);
        osidebug_command(dbg, "print KBD", out, sizeof out);
        CHECK(!strncmp(out, "$DF00", 5), "a label: %s", out);
        osidebug_command(dbg, "print pc", out, sizeof out);
        CHECK(!strncmp(out, "$0310", 5), "pc: %s", out);
        osidebug_command(dbg, "print vpos < 256 && hpos < 65 && frame >= 0 && cycles > 0", out, sizeof out);
        CHECK(!strncmp(out, "$01", 3), "vpos hpos frame cycles: %s", out);
        osidebug_command(dbg, "print nonesuch", out, sizeof out);
        CHECK(strstr(out, "error: unknown name"), "an unknown name: %s", out);
        osidebug_command(dbg, "regs", out, sizeof out);
        CHECK(strstr(out, "PC=0310") && strstr(out, "next: 0310") && strstr(out, "JMP"), "regs: %s", out);
        osidebug_command(dbg, "set a $5A", out, sizeof out);
        CHECK(cpu().a == 0x5A, "set a");
        osidebug_command(dbg, "set z 0", out, sizeof out);
        CHECK(!cpu().z, "set z");
        osidebug_command(dbg, "disasm $300 3", out, sizeof out);
        CHECK(strstr(out, "0300  A9 41") && strstr(out, "LDA   #$41") && strstr(out, "STA   $D085"), "disasm: %s", out);
        osidebug_command(dbg, "mem $DF00 4", out, sizeof out);
        CHECK(strstr(out, "CPU space") && strstr(out, "I/O: keyboard"), "mem names the register: %s", out);
        osidebug_command(dbg, "mem vram $84 4", out, sizeof out);
        CHECK(strstr(out, "VRAM space") && strstr(out, "41"), "mem vram: %s", out);
        osidebug_command(dbg, "poke $0600 1 2 3", out, sizeof out);
        CHECK(peek(0x0600) == 1 && peek(0x0602) == 3, "poke: %s", out);
        osidebug_command(dbg, "poke vram $86 $42", out, sizeof out);
        {
            uint8_t cellval;
            osidebug_read(dbg, OSI_SPACE_VRAM, 0x86, &cellval, 1);
            CHECK(cellval == 0x42, "poke vram");
        }
        osidebug_command(dbg, "break $0305 a == 3", out, sizeof out);
        CHECK(strstr(out, "breakpoint #"), "break: %s", out);
        osidebug_command(dbg, "bpw $D085 value == $41", out, sizeof out);
        osidebug_command(dbg, "bpr $0210", out, sizeof out);
        osidebug_command(dbg, "bpa $0211-$0212", out, sizeof out);
        osidebug_command(dbg, "bpw $0210 ((", out, sizeof out);
        CHECK(strstr(out, "error"), "a bad condition is an error: %s", out);
        osidebug_command(dbg, "breaks", out, sizeof out);
        CHECK(strstr(out, "Exec  $0305  if a == 3") && strstr(out, "Write  $D085  if value == $41") &&
              strstr(out, "Read  $0210") && strstr(out, "Access  $0211-$0212"), "breaks: %s", out);
        osidebug_command(dbg, "delete $0305", out, sizeof out);
        {
            osidebug_breakpoint list[8];
            char cmd[32];
            int num = osidebug_breakpoint_list(dbg, list, 8);
            CHECK(num == 3 && list[0].type == OSIDEBUG_BP_WRITE, "three left");
            snprintf(cmd, sizeof cmd, "disable #%d", list[0].id);
            osidebug_command(dbg, cmd, out, sizeof out);
        }
        osidebug_command(dbg, "breaks", out, sizeof out);
        CHECK(!strstr(out, "Exec") && strstr(out, "(disabled)"), "delete by address, disable by id: %s", out);
        osidebug_command(dbg, "clear", out, sizeof out);
        osidebug_command(dbg, "breaks", out, sizeof out);
        CHECK(strstr(out, "no breakpoints"), "clear");
        osidebug_command(dbg, "label $0310 spin", out, sizeof out);
        osidebug_command(dbg, "print spin", out, sizeof out);
        CHECK(!strncmp(out, "$0310", 5), "label command: %s", out);
        osidebug_command(dbg, "find 8d 85 d0", out, sizeof out);
        CHECK(!strncmp(out, "$0302", 5), "find: %s", out);
        osidebug_command(dbg, "find text D/C/W/M", out, sizeof out);
        CHECK(strstr(out, "$FF5F"), "find text: %s", out);
        osidebug_command(dbg, "find vram 42", out, sizeof out);
        CHECK(strstr(out, "VRAM $86"), "find in vram: %s", out);
        osidebug_command(dbg, "watch $0600", out, sizeof out);
        CHECK(strstr(out, " 0  $0600") != NULL && strstr(out, "$01 (1)"), "watch: %s", out);
        osidebug_command(dbg, "unwatch all", out, sizeof out);
        osidebug_command(dbg, "stack", out, sizeof out);
        CHECK(strstr(out, "S=$28") && strstr(out, "bytes on the stack"), "stack: %s", out);
        osidebug_command(dbg, "video", out, sizeof out);
        CHECK(strstr(out, "$D800") && strstr(out, "MODE"), "video registers: %s", out);
        osidebug_command(dbg, "video rows", out, sizeof out);
        CHECK(strstr(out, "row  4") != NULL || strstr(out, "row 4") != NULL, "video rows: %s", out);
        osidebug_command(dbg, "video bogus", out, sizeof out);
        CHECK(strstr(out, "video: cell"), "video usage");
        osidebug_command(dbg, "screen 4", out, sizeof out);
        CHECK(strstr(out, "row 4  $D080") && strstr(out, "41"), "screen row: %s", out);
        osidebug_command(dbg, "sound", out, sizeof out);
        CHECK(strstr(out, "DAC") && strstr(out, "630 tone"), "sound: %s", out);
        osidebug_command(dbg, "tape", out, sizeof out);
        CHECK(strstr(out, "cassette ACIA") && strstr(out, "stopped"), "tape: %s", out);
        osidebug_command(dbg, "card", out, sizeof out);
        CHECK(strstr(out, "No FujiNet card"), "card: %s", out);
        osidebug_command(dbg, "floppy", out, sizeof out);
        osidebug_command(dbg, "pipe", out, sizeof out);
        osidebug_command(dbg, "trace on", out, sizeof out);
        CHECK(osidebug_trace_enabled(dbg), "trace command");
        osidebug_command(dbg, "trace off", out, sizeof out);
        osidebug_command(dbg, "nonsense", out, sizeof out);
        CHECK(strstr(out, "unknown command"), "unknown command");
        osidebug_command(dbg, "step", out, sizeof out);
        serial = osidebug_stop_serial(dbg);
        sleep_ms(100);
        CHECK(osidebug_is_stopped(dbg), "step command stops again");

        CHECK(osidebug_completions(dbg, "ste", out, sizeof out) == 1 && !strncmp(out, "step", 4), "completes a command");
        CHECK(osidebug_completions(dbg, "print KB", out, sizeof out) >= 1 && strstr(out, "KBD"), "completes a label: %s", out);
        CHECK(osidebug_completions(dbg, "print vp", out, sizeof out) == 1 && strstr(out, "vpos"), "completes a register name");
        CHECK(osidebug_completions(dbg, "save ", out, sizeof out) >= 9, "completes save kinds");
        CHECK(osidebug_completions(dbg, "mem v", out, sizeof out) == 1 && strstr(out, "vram"), "completes a space");

        /* Save */
        snprintf(path, sizeof path, "%s/mem.bin", dir);
        CHECK(osidebug_save(dbg, "mem", path, msg, sizeof msg) == 0 && stat(path, &finfo) == 0 && finfo.st_size == 65536, "save mem: %s", msg);
        snprintf(path, sizeof path, "%s/v.bin", dir);
        CHECK(osidebug_save(dbg, "vram", path, msg, sizeof msg) == 0 && stat(path, &finfo) == 0 && finfo.st_size == 1024, "save vram");
        snprintf(path, sizeof path, "%s/c.bin", dir);
        CHECK(osidebug_save(dbg, "color", path, msg, sizeof msg) == 0 && stat(path, &finfo) == 0 && finfo.st_size == 1024, "save color");
        snprintf(path, sizeof path, "%s/k.bin", dir);
        CHECK(osidebug_save(dbg, "card", path, msg, sizeof msg) == 0 && stat(path, &finfo) == 0 && finfo.st_size == 24576, "save card");
        snprintf(path, sizeof path, "%s/s.ppm", dir);
        CHECK(osidebug_save(dbg, "screen", path, msg, sizeof msg) == 0 && stat(path, &finfo) == 0 && finfo.st_size == 15 + 384 * 192 * 3,
              "save screen: %lld", (long long)finfo.st_size);
        snprintf(path, sizeof path, "%s/r.ppm", dir);
        CHECK(osidebug_save(dbg, "raster", path, msg, sizeof msg) == 0 && stat(path, &finfo) == 0 && finfo.st_size == 15 + 512 * 256 * 3,
              "save raster: %lld", (long long)finfo.st_size);
        snprintf(path, sizeof path, "%s/t.txt", dir);
        CHECK(osidebug_save(dbg, "text", path, msg, sizeof msg) == 0 && stat(path, &finfo) == 0, "save text");
        snprintf(path, sizeof path, "%s/d.asm", dir);
        CHECK(osidebug_save(dbg, "dis", path, msg, sizeof msg) == 0 && stat(path, &finfo) == 0 && finfo.st_size > 10000, "save dis");
        snprintf(path, sizeof path, "%s/r.txt", dir);
        CHECK(osidebug_save(dbg, "regs", path, msg, sizeof msg) == 0 && stat(path, &finfo) == 0 && finfo.st_size > 100, "save regs");
        CHECK(osidebug_save(dbg, "bogus", path, msg, sizeof msg) == -1 && strstr(msg, "Unknown save kind"), "unknown kind");
        CHECK(osidebug_save(dbg, "mem", "/nonexistent/dir/x", msg, sizeof msg) == -1, "an unwritable path");
    }

    /* ---- frame and scanline stepping ---- */
    {
        osidebug_video vid0, vid1;
        osidebug_video_get(dbg, &vid0);
        serial = osidebug_stop_serial(dbg);
        osidebug_frame(dbg, 2);
        CHECK(wait_stop(serial, 3000), "frame stops");
        reason(buf, sizeof buf, &addr);
        osidebug_video_get(dbg, &vid1);
        CHECK(!strncmp(buf, "frame at $", 10) && vid1.frame >= vid0.frame + 2, "frame 2: %s (%u -> %u)", buf, vid0.frame, vid1.frame);
        serial = osidebug_stop_serial(dbg);
        osidebug_scanline(dbg, 20);
        CHECK(wait_stop(serial, 3000), "scanline stops");
        reason(buf, sizeof buf, &addr);
        CHECK(!strncmp(buf, "scanline at $", 13), "scanline reason: %s", buf);
    }

    /* ---- a JAM ---- */
    set_pc(0x0350);
    CHECK(run_until_stop(2000), "a JAM stops the machine");
    reason(buf, sizeof buf, &addr);
    CHECK(!strcmp(buf, "JAM at $0350") && cpu().jammed, "JAM reason: %s", buf);

    /* ---- a power cycle with the debugger attached: from the reset vector to the keyboard routine ---- */
    osidebug_power_down(dbg);
    osi_host_stop();
    CHECK(start_host(1, 1) == 0, "restart with a card");
    serial = osidebug_stop_serial(dbg);
    osidebug_power_up(dbg);
    CHECK(osidebug_is_attached(dbg) && wait_stop(serial, 3000), "a power cycle re-attaches and stops at the reset entry");
    reason(buf, sizeof buf, &addr);
    CHECK(addr == 0xFF00 && !strncmp(buf, "stopped", 7), "stopped at $FF00: %s", buf);
    {
        osidebug_card crd;
        osidebug_region map[40];
        int num = osidebug_memory_map(dbg, map, 40), named = 0;
        char info[200];
        unsigned expect = 0;

        osidebug_card_get(dbg, &crd);
        CHECK(crd.present && !crd.link_up && (crd.enabled & C1P_SET_ALL) == C1P_SET_ALL && crd.saved == C1P_SET_ALL, "the card: enabled $%02X", crd.enabled);
        osidebug_card_info(dbg, info, sizeof info);
        CHECK(!strncmp(info, "FujiNet card: RAM on, floppy on, link down; drive A track", 56), "card info: %s", info);
        for (int idx = 0; idx < num; idx++)
        {
            CHECK(map[idx].low == expect, "gap-free with a card at %04X", expect);
            expect = (unsigned)map[idx].high + 1;
            if (!strcmp(map[idx].name, "card RAM block 1") && map[idx].low == 0x2000 && map[idx].high == 0x3FFF) named |= 1;
            if (!strcmp(map[idx].name, "card RAM block 2") && map[idx].low == 0x4000 && map[idx].high == 0x5FFF) named |= 2;
            if (!strcmp(map[idx].name, "card RAM block 3") && map[idx].low == 0x6000 && map[idx].high == 0x7FFF) named |= 4;
            if (!strcmp(map[idx].name, "floppy PIA") && map[idx].low == 0xC000 && map[idx].high == 0xC0FF) named |= 8;
            if (!strcmp(map[idx].name, "pipe") && map[idx].low == 0xC200 && map[idx].high == 0xC203) named |= 16;
        }
        CHECK(expect == 0x10000 && named == 31 && num < 32, "memory map with a card: %d regions, %02X", num, named);
        osidebug_command(dbg, "floppy", buf, sizeof buf);
        CHECK(strstr(buf, "PIA:") && strstr(buf, "ACIA:"), "floppy text: %s", buf);
        osidebug_command(dbg, "pipe", buf, sizeof buf);
        CHECK(strstr(buf, "STATUS $") && strstr(buf, "link down"), "pipe text: %s", buf);
        osidebug_write(dbg, OSI_SPACE_CARD, 0, 0x77);
        osidebug_write(dbg, OSI_SPACE_CPU, 0x2001, 0x78);
        {
            uint8_t bytes[2];
            osidebug_read(dbg, OSI_SPACE_CARD, 0, bytes, 2);
            CHECK(bytes[0] == 0x77 && bytes[1] == 0x78, "card RAM through both spaces");
        }
    }
    {
        int bpid = osidebug_breakpoint_add(dbg, OSIDEBUG_BP_EXEC, 0xFD00, 0xFD00, NULL);
        osidebug_line lines[1];
        int pcl;
        CHECK(bpid > 0, "a break at INPUTC");
        CHECK(run_until_stop(10000), "the monitor reaches its keyboard routine");
        reason(buf, sizeof buf, &addr);
        CHECK(!strcmp(buf, "breakpoint: exec $FD00") && addr == 0xFD00, "stopped at INPUTC: %s", buf);
        osidebug_disassemble(dbg, 0xFD00, lines, 1, &pcl);
        CHECK(!strcmp(lines[0].label, "INPUTC") && pcl == 0 && lines[0].has_breakpoint && lines[0].is_pc, "INPUTC is the PC line");
        {
            osidebug_io iost;
            osidebug_io_get(dbg, &iost);
            CHECK(iost.baud == 300 && iost.acia_cr == 0x11, "the monitor set the cassette ACIA to 300 baud, CR %02X", iost.acia_cr);
        }
        osidebug_command(dbg, "screen", buf, sizeof buf);
        CHECK(strstr(buf, "D/C/W/M ?") != NULL, "the menu is on the screen: %s", buf);
        {
            osidebug_screen_write wrlog[64];
            int num = osidebug_screen_writes(dbg, NULL, wrlog, 64), outch = 0;
            for (int idx = 0; idx < num; idx++)
                if (wrlog[idx].pc >= 0xBF00 && wrlog[idx].pc <= 0xBFFF)
                    outch++;
            CHECK(outch >= 9, "OUTCH wrote the menu to the screen: %d of %d writes", outch, num);
        }
        /* INPUTC loops until a key is down: stepping out of it waits for that */
        osidebug_step_out(dbg);
        CHECK(still_running(300), "step out waits for the routine to return");
        osidebug_stop(dbg);
        sleep_ms(100);
        CHECK(osidebug_is_stopped(dbg), "and stop breaks in");
        osidebug_breakpoint_remove(dbg, bpid);
    }

    /* ---- detach lets it run ---- */
    {
        uint64_t frm0;
        osidebug_detach(dbg);
        CHECK(!osidebug_is_attached(dbg) && !osidebug_is_stopped(dbg), "detached and running");
        frm0 = osi_host_frame_count();
        sleep_ms(300);
        CHECK(osi_host_frame_count() > frm0 + 5, "frames flow after detach");
        osidebug_stop(dbg);
        CHECK(osidebug_is_attached(dbg), "stop attaches again");
        sleep_ms(200);
        CHECK(osidebug_is_stopped(dbg), "and stops");
    }

    osidebug_free(dbg);
    osi_host_stop();
    {
        char cmd[400];
        snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
        if (system(cmd) != 0)
            printf("(could not remove %s)\n", dir);
    }
    printf(fails ? "debug_test: %d failed\n" : "debug_test: ok\n", fails);
    return fails != 0;
}
