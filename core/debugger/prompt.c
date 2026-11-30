/*
 * prompt.c -- the debugger's command line (osidebug_command) and its Tab
 * completion. Every command is a thin layer over the public API, so a
 * window's buttons and the prompt can never disagree.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "osimemtools.h"
#include "osividtab.h"
#include "debugger_internal.h"

typedef struct {
    char *dst;
    int cap, len;
} outbuf;

static void out(outbuf *obuf, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void out(outbuf *obuf, const char *fmt, ...)
{
    va_list args;
    int num;
    if (obuf->len >= obuf->cap - 1)
        return;
    va_start(args, fmt);
    num = vsnprintf(obuf->dst + obuf->len, (size_t)(obuf->cap - obuf->len), fmt, args);
    va_end(args);
    if (num > 0)
        obuf->len += num < obuf->cap - obuf->len ? num : obuf->cap - obuf->len - 1;
}

static const char *const commands[] = {
    "help", "step", "over", "out", "run", "stop", "runto", "scanline", "frame",
    "break", "bpr", "bpw", "bpa", "delete", "enable", "disable", "clear", "breaks",
    "print", "regs", "set", "mem", "poke", "stack", "video", "screen", "keys", "sound",
    "tape", "card", "floppy", "pipe", "label", "labels", "disasm", "trace", "watch",
    "unwatch", "find", "save", NULL,
};

static const char *help_text =
    "step [n]               run n instructions (F7)\n"
    "over                   step over a JSR (F8)\n"
    "out                    run until the routine's RTS or RTI (Shift+F8)\n"
    "run | stop             go / break\n"
    "runto <addr>           run until PC = addr\n"
    "scanline [n] | frame [n]   run until the beam has moved n lines / n frames\n"
    "break <addr>[-<end>] [cond]            execute breakpoint\n"
    "bpr | bpw | bpa <addr>[-<end>] [cond]  CPU data read / write / either (dummy reads count)\n"
    "delete <id|addr> | enable <id> | disable <id> | clear | breaks\n"
    "print <expr>           e.g. print a, print [$D085], print w[$FFFC], print cpu[$FD00] & 8\n"
    "regs                   A X Y S P PC and the flags, the stack, the cycle count\n"
    "set <reg> <expr>       e.g. set pc $FD00, set a 0, set z 1\n"
    "mem <space> <addr> [len]    dump memory (no side effects); space is cpu (default),\n"
    "                       vram, color or card\n"
    "poke <space> <addr> <v...>  write memory (RAM, the screen, colour, card RAM, $D800)\n"
    "stack                  the 6502 stack\n"
    "video [section]        $D800 and the video: cell registers colours rows writes timing\n"
    "screen [row]           the screen as text, or one row with its codes\n"
    "keys | sound | tape    the keyboard matrix; the DAC and the 630's tone; the cassette\n"
    "card | floppy | pipe   the FujiNet card; its floppy PIA and ACIA; its pipe\n"
    "label <addr> [name] | labels [file]\n"
    "disasm [addr] [n]\n"
    "trace [on|off|clear|n] record / show the last n instructions\n"
    "watch [space] [expr|lo-hi]  add to / list the watch list; unwatch <n|all>\n"
    "find [space] [hex] <bytes> | find [space] text <string>   search a stopped space\n"
    "save <dis|mem|vram|color|card|screen|raster|text|regs> <file>\n"
    "Expressions: $D000 0xD000 D000h 53248 %1010 o17; registers a x y s p pc, flags n v b d i z c;\n"
    "[addr] a CPU byte, w[addr] a little-endian word, cpu[] vram[] color[] card[] the four spaces;\n"
    "labels (KBD, INPUTC, ...); vpos hpos frame cycles; in a condition value, old (before a write)\n"
    "and addr; C operators.\n";

static char *next_tok(char **cur)
{
    char *str = *cur, *tok;
    while (*str && isspace((unsigned char)*str))
        str++;
    if (!*str)
    {
        *cur = str;
        return NULL;
    }
    tok = str;
    while (*str && !isspace((unsigned char)*str))
        str++;
    if (*str)
        *str++ = '\0';
    *cur = str;
    return tok;
}

static char *rest_of(char *cur)
{
    while (*cur && isspace((unsigned char)*cur))
        cur++;
    return cur;
}

static int eval(osidebug *dbg, outbuf *obuf, const char *text, long *val)
{
    char err[96];
    if (osidebug_eval(dbg, text, val, err, sizeof err) != 0)
    {
        out(obuf, "error: %s\n", err);
        return -1;
    }
    return 0;
}

/* "<addr>" or "<addr>-<end>" */
static int range(osidebug *dbg, outbuf *obuf, char *tok, long *first, long *last)
{
    char *dash = strchr(tok + 1, '-');
    if (dash)
    {
        *dash = '\0';
        if (eval(dbg, obuf, tok, first) || eval(dbg, obuf, dash + 1, last))
            return -1;
        return 0;
    }
    if (eval(dbg, obuf, tok, first))
        return -1;
    *last = *first;
    return 0;
}

/* cpu, vram, color, card (and short forms), else -1 */
static int space_by_name(const char *name)
{
    static const struct { const char *name; int space; } map[] = {
        {"cpu", OSI_SPACE_CPU}, {"mem", OSI_SPACE_CPU}, {"ram", OSI_SPACE_CPU},
        {"vram", OSI_SPACE_VRAM}, {"screen", OSI_SPACE_VRAM},
        {"color", OSI_SPACE_COLOR}, {"colour", OSI_SPACE_COLOR},
        {"card", OSI_SPACE_CARD},
    };
    for (unsigned idx = 0; idx < sizeof map / sizeof map[0]; idx++)
        if (!strcasecmp(map[idx].name, name))
            return map[idx].space;
    return -1;
}

/* An optional leading space word ("vram 10", "card 100") on a watch or find:
 * its space, with *text moved past it; CPU when there is none. */
static int watch_space(char **text)
{
    char *word_start = *text, *word_end = word_start;
    int space;

    while (*word_end && !isspace((unsigned char)*word_end))
        word_end++;
    if (word_end - word_start >= 3 && word_end - word_start < 10)
    {
        char word[10];
        memcpy(word, word_start, (size_t)(word_end - word_start));
        word[word_end - word_start] = '\0';
        space = space_by_name(word);
        if (space >= 0)
        {
            *text = rest_of(word_end);
            return space;
        }
    }
    return OSI_SPACE_CPU;
}

static void show_regs(osidebug *dbg, outbuf *obuf)
{
    osidebug_cpu cpu;
    osidebug_line line;
    int pcl;

    osidebug_cpu_get(dbg, &cpu);
    out(obuf, "A=%02X X=%02X Y=%02X S=%02X P=%02X [%c%c-%c%c%c%c%c]  PC=%04X%s%s\n", cpu.a, cpu.x, cpu.y, cpu.s, cpu.p,
        cpu.n ? 'N' : 'n', cpu.v ? 'V' : 'v', cpu.b ? 'B' : 'b', cpu.d ? 'D' : 'd', cpu.i ? 'I' : 'i', cpu.z ? 'Z' : 'z',
        cpu.c ? 'C' : 'c', cpu.pc, cpu.jammed ? "  JAMMED (BREAK frees it)" : "", cpu.in_reset ? "  IN RESET" : "");
    if (cpu.stack_n)
    {
        out(obuf, "stack:");
        for (int idx = 0; idx < cpu.stack_n; idx++)
            out(obuf, " %02X", cpu.stack[idx]);
        out(obuf, "\n");
    }
    if (osidebug_disassemble(dbg, (uint16_t)cpu.pc, &line, 1, &pcl) == 1)
        out(obuf, "next: %04X  %-9s %s\n", line.address, line.bytes, line.disasm);
    out(obuf, "line %d cycle %d  frame %u  cycles %llu  instructions %llu  %u Hz\n", cpu.vpos, cpu.hpos, cpu.frame,
        (unsigned long long)cpu.cycles, (unsigned long long)cpu.instructions, cpu.cpu_hz);
}

static void dump(outbuf *obuf, int space, uint32_t addr, const uint8_t *bytes, int num)
{
    static const int width[4] = { 4, 3, 3, 4 };
    static const unsigned mask[4] = { 0xffff, 0x3ff, 0x3ff, 0x7fff };

    for (int idx = 0; idx < num; idx += 16)
    {
        out(obuf, "%0*X ", width[space], (addr + (uint32_t)idx) & mask[space]);
        for (int col = 0; col < 16; col++)
        {
            if (col < num - idx)
                out(obuf, " %02X", bytes[idx + col]);
            else
                out(obuf, "   ");
        }
        out(obuf, "  ");
        for (int col = 0; col < 16 && idx + col < num; col++)
            out(obuf, "%c", (bytes[idx + col] >= 0x20 && bytes[idx + col] < 0x7f) ? bytes[idx + col] : '.');
        out(obuf, "\n");
    }
}

/* the I/O register names in a dumped CPU range */
static void dump_names(outbuf *obuf, int space, uint32_t addr, int num)
{
    if (space != OSI_SPACE_CPU)
        return;
    for (int idx = 0; idx < num; idx++)
    {
        const char *regname = osidebug_io_name((uint16_t)(addr + (uint32_t)idx));
        if (regname)
            out(obuf, "  %04X %s\n", (unsigned)(addr + (uint32_t)idx) & 0xffff, regname);
    }
}

static void list_breaks(osidebug *dbg, outbuf *obuf)
{
    osidebug_breakpoint bpts[128];
    int num = osidebug_breakpoint_list(dbg, bpts, 128);
    if (!num)
    {
        out(obuf, "no breakpoints\n");
        return;
    }
    for (int idx = 0; idx < num; idx++)
    {
        char desc[256];
        osibp_describe(dbg, &bpts[idx], desc, sizeof desc);
        out(obuf, "#%d %s%s  hits %u\n", bpts[idx].id, desc, bpts[idx].enabled ? "" : " (disabled)", bpts[idx].hits);
    }
}

/* break / bpr / bpw / bpa : "<a>[-<end>] [condition]" */
static void add_bp(osidebug *dbg, outbuf *obuf, int type, char *args)
{
    char *tok = next_tok(&args);
    long first, last;
    int bpid;

    if (!tok)
    {
        out(obuf, "usage: <addr>[-<end>] [condition]\n");
        return;
    }
    if (range(dbg, obuf, tok, &first, &last))
        return;
    if (first < 0 || last < 0 || first > 0xffff || last > 0xffff)
    {
        out(obuf, "error: address out of range\n");
        return;
    }
    bpid = osidebug_breakpoint_add(dbg, type, (uint16_t)first, (uint16_t)last, rest_of(args));
    if (bpid < 0)
        out(obuf, "error: the condition does not parse, or there is no room\n");
    else
        out(obuf, "breakpoint #%d\n", bpid);
}

/* "set <reg>": an osidebug_reg, else -1 */
static int reg_by_name(const char *name)
{
    for (int reg = 0; reg < OSI_REG_COUNT; reg++)
        if (!strcasecmp(osidebug_reg_name(reg), name))
            return reg;
    return -1;
}

int osidebug_command(osidebug *dbg, const char *command, char *dst, int dstsz)
{
    char line[512];
    char *cur = line, *cmd;
    outbuf obuf = { dst, dstsz, 0 };
    long val, aux;

    if (!dbg || !dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    snprintf(line, sizeof line, "%s", command ? command : "");
    cmd = next_tok(&cur);
    if (!cmd)
        return 0;
    for (char *chp = cmd; *chp; chp++)
        *chp = (char)tolower((unsigned char)*chp);

    if (!strcmp(cmd, "help") || !strcmp(cmd, "?"))
        out(&obuf, "%s", help_text);
    else if (!strcmp(cmd, "step") || !strcmp(cmd, "s"))
    {
        char *tok = next_tok(&cur);
        val = 1;
        if (tok && eval(dbg, &obuf, tok, &val))
            return obuf.len;
        if (!osidebug_is_stopped(dbg))
            out(&obuf, "the machine is running (stop first)\n");
        else
            osidebug_step_n(dbg, (int)val);
    }
    else if (!strcmp(cmd, "over") || !strcmp(cmd, "o"))
        osidebug_step_over(dbg);
    else if (!strcmp(cmd, "out"))
        osidebug_step_out(dbg);
    else if (!strcmp(cmd, "run") || !strcmp(cmd, "go") || !strcmp(cmd, "g"))
        osidebug_resume(dbg);
    else if (!strcmp(cmd, "stop"))
        osidebug_stop(dbg);
    else if (!strcmp(cmd, "runto"))
    {
        char *tok = next_tok(&cur);
        if (!tok || eval(dbg, &obuf, tok, &val))
            return obuf.len;
        osidebug_run_to(dbg, (uint16_t)val);
    }
    else if (!strcmp(cmd, "scanline") || !strcmp(cmd, "frame"))
    {
        char *tok = next_tok(&cur);
        val = 1;
        if (tok && eval(dbg, &obuf, tok, &val))
            return obuf.len;
        if (!strcmp(cmd, "frame"))
            osidebug_frame(dbg, (int)val);
        else
            osidebug_scanline(dbg, (int)val);
    }
    else if (!strcmp(cmd, "break") || !strcmp(cmd, "bp"))
        add_bp(dbg, &obuf, OSIDEBUG_BP_EXEC, cur);
    else if (!strcmp(cmd, "bpr"))
        add_bp(dbg, &obuf, OSIDEBUG_BP_READ, cur);
    else if (!strcmp(cmd, "bpw"))
        add_bp(dbg, &obuf, OSIDEBUG_BP_WRITE, cur);
    else if (!strcmp(cmd, "bpa"))
        add_bp(dbg, &obuf, OSIDEBUG_BP_ACCESS, cur);
    else if (!strcmp(cmd, "delete") || !strcmp(cmd, "enable") || !strcmp(cmd, "disable"))
    {
        char *tok = next_tok(&cur);
        if (!tok)
            out(&obuf, "usage: %s <id>\n", cmd);
        else
        {
            osidebug_breakpoint bpts[128];
            const int num = osidebug_breakpoint_list(dbg, bpts, 128);
            const int is_id = tok[0] == '#';
            long bpid = strtol(is_id ? tok + 1 : tok, NULL, 0);
            int found = 0;

            /* "#3" is an id; a plain number is one when a breakpoint has it,
             * else an address (delete only) */
            for (int idx = 0; idx < num; idx++)
                if (bpts[idx].id == bpid)
                    found = 1;
            if (!found && !is_id && !strcmp(cmd, "delete") && eval(dbg, &obuf, tok, &val) == 0)
            {
                for (int idx = 0; idx < num; idx++)
                    if ((bpts[idx].type & OSIDEBUG_BP_EXEC) && val >= bpts[idx].start && val <= bpts[idx].end)
                    {
                        osidebug_breakpoint_remove(dbg, bpts[idx].id);
                        found = 1;
                    }
                if (!found)
                    out(&obuf, "no breakpoint #%ld or at $%04lX\n", bpid, val & 0xffff);
            }
            else if (!found)
                out(&obuf, "no breakpoint #%ld\n", bpid);
            else if (!strcmp(cmd, "delete"))
                osidebug_breakpoint_remove(dbg, (int)bpid);
            else
                osidebug_breakpoint_enable(dbg, (int)bpid, !strcmp(cmd, "enable"));
        }
    }
    else if (!strcmp(cmd, "clear"))
        osidebug_breakpoint_clear(dbg);
    else if (!strcmp(cmd, "breaks") || !strcmp(cmd, "bl"))
        list_breaks(dbg, &obuf);
    else if (!strcmp(cmd, "print") || !strcmp(cmd, "p"))
    {
        if (eval(dbg, &obuf, rest_of(cur), &val) == 0)
        {
            char bin[17];
            const int bits = (val >= 0 && val < 256) ? 8 : 16;
            for (int idx = 0; idx < bits; idx++)
                bin[idx] = (char)('0' + ((val >> (bits - 1 - idx)) & 1));
            bin[bits] = '\0';
            out(&obuf, val >= 0 && val < 256 ? "$%02lX  %ld  o%lo  %%%s\n" : "$%04lX  %ld  o%lo  %%%s\n",
                (unsigned long)val & 0xffff, val, (unsigned long)val & 0xffff, bin);
        }
    }
    else if (!strcmp(cmd, "regs") || !strcmp(cmd, "r"))
        show_regs(dbg, &obuf);
    else if (!strcmp(cmd, "set"))
    {
        char *regtok = next_tok(&cur);
        int reg = regtok ? reg_by_name(regtok) : -1;
        if (reg < 0)
            out(&obuf, "usage: set <reg> <expr>   (a x y s p pc n v b d i z c)\n");
        else if (eval(dbg, &obuf, rest_of(cur), &val) == 0)
        {
            if (!osidebug_is_stopped(dbg))
                out(&obuf, "the machine is running (stop first)\n");
            else
            {
                osidebug_cpu_set(dbg, reg, (int)val);
                show_regs(dbg, &obuf);
            }
        }
    }
    else if (!strcmp(cmd, "mem") || !strcmp(cmd, "m"))
    {
        char *tok = next_tok(&cur), *lentok;
        uint8_t buf[256];
        int space = OSI_SPACE_CPU;
        if (tok && space_by_name(tok) >= 0)
        {
            space = space_by_name(tok);
            tok = next_tok(&cur);
        }
        lentok = next_tok(&cur);
        aux = 64;
        if (!tok || eval(dbg, &obuf, tok, &val) || (lentok && eval(dbg, &obuf, lentok, &aux)))
        {
            if (!tok)
                out(&obuf, "usage: mem [cpu|vram|color|card] <addr> [len]\n");
            return obuf.len;
        }
        if (aux > 256)
            aux = 256;
        if (aux < 1)
            aux = 1;
        osidebug_read(dbg, space, (uint32_t)val, buf, (int)aux);
        out(&obuf, "%s space\n", osimem_space_name(space));
        dump(&obuf, space, (uint32_t)val, buf, (int)aux);
        dump_names(&obuf, space, (uint32_t)val, (int)aux);
    }
    else if (!strcmp(cmd, "poke"))
    {
        char *tok = next_tok(&cur), *valtok;
        int num = 0, space = OSI_SPACE_CPU;
        if (tok && space_by_name(tok) >= 0)
        {
            space = space_by_name(tok);
            tok = next_tok(&cur);
        }
        if (!tok || eval(dbg, &obuf, tok, &val))
        {
            if (!tok)
                out(&obuf, "usage: poke [cpu|vram|color|card] <addr> <v...>\n");
            return obuf.len;
        }
        while ((valtok = next_tok(&cur)) != NULL)
        {
            if (eval(dbg, &obuf, valtok, &aux))
                return obuf.len;
            osidebug_write(dbg, space, (uint32_t)(val + num), (uint8_t)aux);
            num++;
        }
        out(&obuf, "%d byte%s at %s $%lX\n", num, num == 1 ? "" : "s", osimem_space_name(space), (unsigned long)val);
    }
    else if (!strcmp(cmd, "stack"))
        obuf.len += osidebug_text_stack(dbg, dst + obuf.len, dstsz - obuf.len);
    else if (!strcmp(cmd, "screen"))
    {
        char *tok = next_tok(&cur);
        val = -1;
        if (tok && eval(dbg, &obuf, tok, &val))
            return obuf.len;
        obuf.len += osidebug_text_screen(dbg, (int)val, dst + obuf.len, dstsz - obuf.len);
    }
    else if (!strcmp(cmd, "video"))
    {
        /* a short-lived Video tab: it reads the machine and goes away */
        char *arg = next_tok(&cur);
        int section = OSIVID_S_REGISTERS;
        if (arg)
        {
            section = osivid_section_from_name(arg);
            if (section < 0)
            {
                out(&obuf, "video: cell, registers, colours, rows, writes or timing\n");
                return obuf.len;
            }
        }
        {
            osivid_tab *tab = osivid_tab_new(dbg);
            if (!tab)
                out(&obuf, "video: not available\n");
            else
            {
                static char text[16384];
                int len;

                osivid_tab_refresh(tab, 1);
                len = osivid_tab_text(tab, section, text, (int)sizeof text);
                osivid_tab_free(tab);
                if (len > 0)
                    out(&obuf, "%s\n", text);
                else
                    out(&obuf, "video: no frame yet\n");
            }
        }
    }
    else if (!strcmp(cmd, "keys") || !strcmp(cmd, "input"))
        obuf.len += osidebug_text_keys(dbg, dst + obuf.len, dstsz - obuf.len);
    else if (!strcmp(cmd, "sound"))
        obuf.len += osidebug_text_sound(dbg, dst + obuf.len, dstsz - obuf.len);
    else if (!strcmp(cmd, "tape"))
        obuf.len += osidebug_text_tape(dbg, dst + obuf.len, dstsz - obuf.len);
    else if (!strcmp(cmd, "card"))
        obuf.len += osidebug_text_card(dbg, dst + obuf.len, dstsz - obuf.len);
    else if (!strcmp(cmd, "floppy"))
        obuf.len += osidebug_text_floppy(dbg, dst + obuf.len, dstsz - obuf.len);
    else if (!strcmp(cmd, "pipe"))
        obuf.len += osidebug_text_pipe(dbg, dst + obuf.len, dstsz - obuf.len);
    else if (!strcmp(cmd, "label"))
    {
        char *tok = next_tok(&cur), *lname = next_tok(&cur);
        if (!tok || eval(dbg, &obuf, tok, &val))
            return obuf.len;
        osidebug_set_label(dbg, (uint16_t)(val & 0xffff), lname);
    }
    else if (!strcmp(cmd, "labels"))
    {
        char msg[256];
        char *path = rest_of(cur);
        osidebug_load_symbols(dbg, *path ? path : NULL, msg, sizeof msg);
        out(&obuf, "%s\n", msg);
    }
    else if (!strcmp(cmd, "disasm") || !strcmp(cmd, "d"))
    {
        char *tok = next_tok(&cur), *cnttok = next_tok(&cur);
        osidebug_line lines[64];
        osidebug_cpu cpu;
        int pcl, cnt;
        osidebug_cpu_get(dbg, &cpu);
        val = cpu.pc;
        aux = 16;
        if ((tok && eval(dbg, &obuf, tok, &val)) || (cnttok && eval(dbg, &obuf, cnttok, &aux)))
            return obuf.len;
        if (aux > 64)
            aux = 64;
        if (aux < 1)
            aux = 1;
        cnt = osidebug_disassemble(dbg, (uint16_t)val, lines, (int)aux, &pcl);
        for (int idx = 0; idx < cnt; idx++)
        {
            if (lines[idx].label[0])
                out(&obuf, "%s:\n", lines[idx].label);
            out(&obuf, "%c%c%04X  %-9s %-16s%s%s\n", lines[idx].is_pc ? '>' : ' ',
                lines[idx].has_breakpoint ? '*' : ' ', lines[idx].address, lines[idx].bytes,
                lines[idx].disasm, lines[idx].comment[0] ? "; " : "", lines[idx].comment);
        }
    }
    else if (!strcmp(cmd, "trace"))
    {
        char *tok = next_tok(&cur);
        if (tok && !strcmp(tok, "on"))
            osidebug_trace_enable(dbg, 1);
        else if (tok && !strcmp(tok, "off"))
            osidebug_trace_enable(dbg, 0);
        else if (tok && !strcmp(tok, "clear"))
            osidebug_trace_clear(dbg);
        else
        {
            osidebug_trace trbuf[64];
            int num;
            aux = 16;
            if (tok && eval(dbg, &obuf, tok, &aux))
                return obuf.len;
            if (aux > 64)
                aux = 64;
            if (aux < 1)
                aux = 1;
            num = osidebug_trace_read(dbg, trbuf, (int)aux);
            if (!num)
                out(&obuf, "trace is %s and empty\n", osidebug_trace_enabled(dbg) ? "on" : "off");
            for (int idx = num - 1; idx >= 0; idx--)
            {
                char text[160];
                osidebug_trace_format(&trbuf[idx], text, sizeof text);
                out(&obuf, "%10llu %3d:%3d  %s\n", (unsigned long long)trbuf[idx].cycles, trbuf[idx].vpos, trbuf[idx].hpos, text);
            }
        }
    }
    else if (!strcmp(cmd, "watch"))
    {
        char *text = rest_of(cur);
        int space = watch_space(&text);

        if (*text && osiwatch_add(space, text) < 0)
            out(&obuf, "no room for another watch\n");
        if (!osiwatch_count())
            out(&obuf, "no watches (watch [cpu|vram|color|card] <addr|label|lo-hi>)\n");
        else
            for (int idx = 0; idx < osiwatch_count(); idx++)
            {
                char text_line[160];
                osiwatch_format(dbg, idx, text_line, sizeof text_line);
                out(&obuf, "%2d  %s\n", idx, text_line);
            }
    }
    else if (!strcmp(cmd, "unwatch"))
    {
        char *token = next_tok(&cur);
        if (token && !strcmp(token, "all"))
            osiwatch_clear();
        else if (token && eval(dbg, &obuf, token, &val))
            return obuf.len;
        else if (token)
            osiwatch_remove((int)val);
        else
            out(&obuf, "unwatch <n|all>\n");
    }
    else if (!strcmp(cmd, "find"))
    {
        char *text = rest_of(cur), *token;
        const int space = watch_space(&text);
        int kind = OSISEARCH_HEX, count = 0, flags = 0, found;
        uint8_t pat[OSISEARCH_MAX], mask;
        uint32_t hit[32];
        char joined[160];

        cur = text;
        token = next_tok(&cur);
        if (token && !strcmp(token, "text"))
        {
            kind = OSISEARCH_TEXT;
            token = rest_of(cur);
        }
        else if (token && !strcmp(token, "hex"))
            token = rest_of(cur);
        else if (token)
        {
            snprintf(joined, sizeof joined, "%s %s", token, rest_of(cur));
            token = joined;
        }
        if (!token || !*token || !osisearch_parse(kind, token, pat, &count, &mask, &flags))
        {
            out(&obuf, "find [space] [hex] <bytes> | find [space] text <string>\n");
            return obuf.len;
        }
        found = osidebug_search(dbg, space, pat, count, mask, flags, 0, 0xffffffffu, hit, 32);
        if (found < 0)
            out(&obuf, "stop the machine first\n");
        else if (!found)
            out(&obuf, "not found\n");
        else
            for (int idx = 0; idx < found; idx++)
            {
                if (space == OSI_SPACE_CPU)
                    out(&obuf, "$%04X\n", hit[idx]);
                else
                    out(&obuf, "%s $%X\n", osimem_space_name(space), hit[idx]);
            }
    }
    else if (!strcmp(cmd, "save"))
    {
        char *kind = next_tok(&cur);
        char *path = rest_of(cur);
        char msg[300];
        if (!kind || !*path)
            out(&obuf, "usage: save <dis|mem|vram|color|card|screen|raster|text|regs> <file>\n");
        else
        {
            osidebug_save(dbg, kind, path, msg, sizeof msg);
            out(&obuf, "%s\n", msg);
        }
    }
    else
        out(&obuf, "unknown command '%s' (try help)\n", cmd);

    return obuf.len;
}

int osidebug_completions(osidebug *dbg, const char *prefix, char *dst, int dstsz)
{
    outbuf obuf = { dst, dstsz, 0 };
    const char *word;
    size_t num;
    int count = 0;
    const int first_word = !strchr(prefix ? prefix : "", ' ');

    if (!dbg || !dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    if (!prefix)
        prefix = "";
    word = strrchr(prefix, ' ');
    word = word ? word + 1 : prefix;
    num = strlen(word);

    if (first_word)
    {
        for (int idx = 0; commands[idx]; idx++)
            if (!strncmp(commands[idx], word, num))
            {
                out(&obuf, "%s\n", commands[idx]);
                count++;
            }
        return count;
    }
    if (!strncmp(prefix, "save ", 5) && !strchr(prefix + 5, ' '))
    {
        static const char *const kinds[] = { "dis", "mem", "vram", "color", "card", "screen", "raster",
                                             "text", "regs", NULL };
        for (int idx = 0; kinds[idx]; idx++)
            if (!strncmp(kinds[idx], word, num))
            {
                out(&obuf, "%s\n", kinds[idx]);
                count++;
            }
        return count;
    }
    if (!strncmp(prefix, "video ", 6) && !strchr(prefix + 6, ' '))
    {
        for (int idx = 0; idx < OSIVID_S_COUNT; idx++)
            if (!strncmp(osivid_section_key(idx), word, num))
            {
                out(&obuf, "%s\n", osivid_section_key(idx));
                count++;
            }
        return count;
    }
    if ((!strncmp(prefix, "mem ", 4) && !strchr(prefix + 4, ' ')) ||
        (!strncmp(prefix, "poke ", 5) && !strchr(prefix + 5, ' ')))
    {
        static const char *const spaces[] = { "cpu", "vram", "color", "card", NULL };
        for (int idx = 0; spaces[idx]; idx++)
            if (!strncmp(spaces[idx], word, num))
            {
                out(&obuf, "%s\n", spaces[idx]);
                count++;
            }
        return count;
    }
    for (int idx = 0; osidebug_reg_names[idx]; idx++)
        if (num && !strncmp(osidebug_reg_names[idx], word, num))
        {
            out(&obuf, "%s\n", osidebug_reg_names[idx]);
            count++;
        }
    {
        symtab *symt = osidebug_symbols(dbg);
        const char *name;
        osi_host_lock();
        for (int idx = 0; (name = symtab_name_at(symt, idx)) != NULL && count < 200; idx++)
            if (num && !strncasecmp(name, word, num))
            {
                out(&obuf, "%s\n", name);
                count++;
            }
        osi_host_unlock();
    }
    return count;
}
