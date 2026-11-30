/* memtools: search parsing, the space-aware range parser, the watch list, trace
 * filters, breakpoint text and region names (no machine needed). */
#include <stdio.h>
#include <string.h>

#include "osimemtools.h"
#include "debugger_internal.h"

static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL: %s\n", msg); fails++; } } while (0)

int main(void)
{
    uint8_t pat[OSISEARCH_MAX], mask;
    int count, flags;
    /* JMP $FD00, JSR $FD00, RTS, BEQ, LDA #$41, BRK, LAX $20 (undocumented) */
    osidebug_trace jmp = { .pc = 0x0300, .len = 3, .bytes = { 0x4C, 0x00, 0xFD } };
    osidebug_trace jsr = { .pc = 0x0303, .len = 3, .bytes = { 0x20, 0x00, 0xFD } };
    osidebug_trace rts = { .pc = 0x0910, .len = 1, .bytes = { 0x60 } };
    osidebug_trace beq = { .pc = 0x0A10, .len = 2, .bytes = { 0xF0, 0x04 } };
    osidebug_trace brk = { .pc = 0x0A20, .len = 1, .bytes = { 0x00 } };
    osidebug_trace lda = { .pc = 0x0500, .len = 2, .bytes = { 0xA9, 0x41 } };
    osidebug_trace lax = { .pc = 0x0520, .len = 2, .bytes = { 0xA7, 0x20 } };
    char buf[160];
    osidebug *dbg = osidebug_create();
    uint32_t low, high;

    CHECK(dbg != NULL, "an engine without a machine");
    CHECK(osisearch_parse(OSISEARCH_HEX, "5A 3c,$FF 0x10", pat, &count, &mask, &flags), "hex parses");
    CHECK(count == 4 && pat[0] == 0x5A && pat[1] == 0x3C && pat[2] == 0xFF && pat[3] == 0x10, "hex bytes");
    CHECK(mask == 0xFF && flags == 0, "hex mask/flags");
    CHECK(osisearch_parse(OSISEARCH_HEX, "5", pat, &count, &mask, &flags) && count == 1 && pat[0] == 5,
          "lone digit");
    CHECK(!osisearch_parse(OSISEARCH_HEX, "zz", pat, &count, &mask, &flags), "bad hex");
    CHECK(!osisearch_parse(OSISEARCH_HEX, "  ", pat, &count, &mask, &flags), "empty hex");
    CHECK(osisearch_parse(OSISEARCH_TEXT, "Ab", pat, &count, &mask, &flags) && count == 2 &&
          pat[0] == 'A' && (flags & OSIDEBUG_SEARCH_NOCASE), "text");

    /* ranges, by space */
    CHECK(osisym_parse_range(dbg, OSI_SPACE_CPU, "0810-0812", &low, &high) && low == 0x810 && high == 0x812,
          "cpu range");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_CPU, "$812..$810", &low, &high) && low == 0x810 && high == 0x812,
          "swapped");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_CPU, "INPUTC", &low, &high) && low == 0xFD00 && high == 0xFD00,
          "a built-in label");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_CPU, "INPUTC+3", &low, &high) && low == 0xFD03, "label + n");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_CPU, "KBD", &low, &high) && low == 0xDF00, "KBD");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_CPU, "D000h", &low, &high) && low == 0xD000, "D000h");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_CPU, "$C000-$C0FF", &low, &high) && low == 0xC000 && high == 0xC0FF,
          "hex range");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_CPU, "FFFF", &low, &high) && low == 0xFFFF, "bare hex");
    CHECK(!osisym_parse_range(dbg, OSI_SPACE_CPU, "nonesuch", &low, &high), "an unknown name");
    CHECK(!osisym_parse_range(dbg, OSI_SPACE_CPU, "$10000", &low, &high), "past $FFFF");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_VRAM, "10,20", &low, &high) && low == 10 * 32 + 20, "vram row,col");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_VRAM, "10,20-12,30", &low, &high) && low == 10 * 32 + 20 &&
          high == 12 * 32 + 30, "vram row,col range");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_VRAM, "3FF", &low, &high) && low == 0x3FF, "vram last cell");
    CHECK(!osisym_parse_range(dbg, OSI_SPACE_VRAM, "400", &low, &high) && !osisym_parse_range(dbg, OSI_SPACE_VRAM, "32,0", &low, &high),
          "vram stops at $3FF");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_COLOR, "4,5", &low, &high) && low == 4 * 32 + 5, "color row,col");
    CHECK(osisym_parse_range(dbg, OSI_SPACE_CARD, "5FFF", &low, &high) && low == 0x5FFF, "card's last byte");
    CHECK(!osisym_parse_range(dbg, OSI_SPACE_CARD, "6000", &low, &high), "card stops at $5FFF");
    CHECK(!osisym_parse_range(dbg, 4, "0", &low, &high), "no fifth space");

    osiwatch_clear();
    CHECK(osiwatch_add(OSI_SPACE_CPU, "  $0210 ") == 0 && osiwatch_add(OSI_SPACE_VRAM, "4,5") == 1, "add");
    CHECK(osiwatch_add(OSI_SPACE_CPU, "   ") == -1 && osiwatch_add(9, "x") == -1, "empty or bad-space add refused");
    CHECK(osiwatch_count() == 2 && !strcmp(osiwatch_text(0), "$0210"), "text trimmed");
    CHECK(osiwatch_space(0) == OSI_SPACE_CPU && osiwatch_space(1) == OSI_SPACE_VRAM, "spaces kept");
    CHECK(osiwatch_range(dbg, 1, &low, &high) && low == 133 && high == 133, "watch range in its space");
    osiwatch_format(dbg, 1, buf, sizeof buf);
    CHECK(!strncmp(buf, "4,5", 3) && strstr(buf, "VRAM $085"), "vram watch text");
    {
        unsigned gen = osiwatch_generation();
        osiwatch_remove(0);
        CHECK(osiwatch_count() == 1 && !strcmp(osiwatch_text(0), "4,5") && osiwatch_space(0) == OSI_SPACE_VRAM,
              "remove");
        CHECK(osiwatch_generation() != gen, "generation bumps");
    }
    osiwatch_clear();
    CHECK(osiwatch_count() == 0, "clear");

    CHECK(osidebug_trace_match(&jmp, OSIDEBUG_TRACE_ALL, 0, 0), "all");
    CHECK(osidebug_trace_match(&jmp, OSIDEBUG_TRACE_BRANCHES, 0, 0), "JMP is a branch");
    CHECK(osidebug_trace_match(&jsr, OSIDEBUG_TRACE_BRANCHES, 0, 0), "JSR is a call");
    CHECK(osidebug_trace_match(&rts, OSIDEBUG_TRACE_BRANCHES, 0, 0), "RTS is a return");
    CHECK(osidebug_trace_match(&beq, OSIDEBUG_TRACE_BRANCHES, 0, 0), "BEQ branches");
    CHECK(osidebug_trace_match(&brk, OSIDEBUG_TRACE_BRANCHES, 0, 0), "BRK counts");
    CHECK(!osidebug_trace_match(&lda, OSIDEBUG_TRACE_BRANCHES, 0, 0), "LDA is not one");
    CHECK(osidebug_trace_match(&jmp, OSIDEBUG_TRACE_RANGE, 0x0300, 0x03FF), "in range");
    CHECK(!osidebug_trace_match(&lda, OSIDEBUG_TRACE_RANGE, 0x0300, 0x03FF), "out of range");
    CHECK(osidebug_trace_match(&jmp, OSIDEBUG_TRACE_RANGE, 0x03FF, 0x0300), "range swaps");
    osidebug_trace_format(&jmp, buf, sizeof buf);
    CHECK(!strncmp(buf, "0300  4C 00 FD  JMP   $FD00", 27), "trace format");
    osidebug_trace_format(&lax, buf, sizeof buf);
    CHECK(strstr(buf, "*LAX") != NULL, "an undocumented opcode is starred");

    {
        osidebug_breakpoint bpt;
        memset(&bpt, 0, sizeof bpt);
        bpt.type = OSIDEBUG_BP_WRITE; bpt.start = 0xD085; bpt.end = 0xD0FF;
        snprintf(bpt.condition, sizeof bpt.condition, "value != old");
        osibp_describe(dbg, &bpt, buf, sizeof buf);
        CHECK(!strcmp(buf, "Write  $D085-$D0FF  if value != old"), "write bp description");
        bpt.type = OSIDEBUG_BP_ACCESS; bpt.start = bpt.end = 0xDF00; bpt.condition[0] = 0;
        osibp_describe(dbg, &bpt, buf, sizeof buf);
        CHECK(!strcmp(buf, "Access  $DF00 (KBD)"), "access bp description, with its label");
        bpt.type = OSIDEBUG_BP_EXEC; bpt.start = bpt.end = 0xFD00;
        osibp_describe(dbg, &bpt, buf, sizeof buf);
        CHECK(!strcmp(buf, "Exec  $FD00 (INPUTC)"), "exec bp description");
        bpt.type = OSIDEBUG_BP_READ; bpt.start = bpt.end = 0x0210;
        osibp_describe(NULL, &bpt, buf, sizeof buf);
        CHECK(!strcmp(buf, "Read  $0210"), "read bp description");
    }
    {
        static const osidebug_region map[] = {
            { 0x0000, 0x1FFF, 1, 1, "RAM 8K" }, { 0xA000, 0xBFFF, 1, 0, "BASIC" },
        };
        CHECK(osimem_region_name(map, 2, 0xA820, buf, sizeof buf) > 0 && !strcmp(buf, "BASIC"), "region name");
        CHECK(osimem_region_name(map, 2, 0x4000, buf, sizeof buf) == 0 && !buf[0], "no region");
    }
    CHECK(!strcmp(osimem_space_name(OSI_SPACE_VRAM), "VRAM") && !strcmp(osimem_space_name(OSI_SPACE_CARD), "CARD") &&
          !strcmp(osimem_space_name(9), "?"), "space names");

    osidebug_free(dbg);
    printf(fails ? "memtools_test: %d failed\n" : "memtools_test: ok\n", fails);
    return fails != 0;
}
