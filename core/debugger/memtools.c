/*
 * memtools -- see core/include/osimemtools.h.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "osimemtools.h"
#include "debugger_internal.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the nominal top of each space */
static long space_top(int space)
{
    static const long top[4] = { 0xFFFF, 0x3FF, 0x3FF, 0x5FFF };
    return space >= 0 && space <= OSI_SPACE_CARD ? top[space] : -1;
}

const char *osimem_space_name(int space)
{
    static const char *const names[4] = { "CPU", "VRAM", "COLOR", "CARD" };
    return space >= 0 && space <= OSI_SPACE_CARD ? names[space] : "?";
}

/* ---- range parsing ------------------------------------------------------------ */

static int hexdigit(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int eval_addr(osidebug *d, int space, const char *text, size_t len, long *out)
{
    char buf[128], err[64];
    long value;

    while (len && isspace((unsigned char)text[0])) { text++; len--; }
    while (len && isspace((unsigned char)text[len - 1])) len--;
    if (!len || len >= sizeof buf) return 0;
    memcpy(buf, text, len);
    buf[len] = '\0';

    if (space == OSI_SPACE_VRAM || space == OSI_SPACE_COLOR) {
        char *comma = strchr(buf, ',');
        if (comma) {
            long row, col;
            osidebug_video vid;
            int cols, rows;
            osidebug_video_get(d, &vid);
            /* with no machine yet, the power-on mode's grid */
            cols = vid.cols ? vid.cols : 32;
            rows = vid.rows ? vid.rows : 32;
            *comma = '\0';
            /* row and column are plain expressions: "10" is ten */
            if (osidebug_eval(d, buf, &row, err, sizeof err) != 0 ||
                osidebug_eval(d, comma + 1, &col, err, sizeof err) != 0 ||
                row < 0 || row >= rows || col < 0 || col >= cols)
                return 0;
            *out = row * cols + col;
            return 1;
        }
    }
    /* A bare 1-4 digit token is hex here (memory fields have always taken
     * "C000"), unless it names a label. */
    if (len <= 4u) {
        size_t pos;
        for (pos = 0; pos < len && hexdigit(buf[pos]); pos++) ;
        if (pos == len && osidebug_label_address(d, buf) < 0) {
            value = strtol(buf, NULL, 16);
            *out = value;
            return value <= space_top(space);
        }
    }
    if (osidebug_eval(d, buf, &value, err, sizeof err) != 0)
        return 0;
    if (value < 0 || value > space_top(space))
        return 0;
    *out = value;
    return 1;
}

/* No operator characters: a number or a label. */
static int plain(const char *t, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++)
        if (strchr("+-*/%&|^<>=!~()[]{}", t[i])) return 0;
    return 1;
}

int osisym_parse_range(osidebug *d, int space, const char *text, uint32_t *low,
                       uint32_t *high)
{
    const char *dots, *cursor;
    size_t len;
    long first, last;

    if (!d || !text || !low || !high || space < 0 || space > OSI_SPACE_CARD) return 0;
    while (isspace((unsigned char)*text)) text++;
    len = strlen(text);
    if (!len) return 0;

    dots = strstr(text, "..");
    if (dots) {
        if (!eval_addr(d, space, text, (size_t)(dots - text), &first) ||
            !eval_addr(d, space, dots + 2, strlen(dots + 2), &last))
            return 0;
    } else {
        int split = 0;
        for (cursor = text + 1; *cursor; cursor++) {
            if (*cursor != '-') continue;
            if (plain(text, (size_t)(cursor - text)) && plain(cursor + 1, strlen(cursor + 1)) &&
                eval_addr(d, space, text, (size_t)(cursor - text), &first) &&
                eval_addr(d, space, cursor + 1, strlen(cursor + 1), &last)) {
                split = 1;
                break;
            }
        }
        if (!split) {
            if (!eval_addr(d, space, text, len, &first)) return 0;
            last = first;
        }
    }
    if (first > last) { long swap = first; first = last; last = swap; }
    *low = (uint32_t)first;
    *high = (uint32_t)last;
    return 1;
}

/* ---- watches ------------------------------------------------------------------ */

static struct {
    pthread_mutex_t mtx;
    char text[OSIWATCH_MAX][96];
    uint8_t space[OSIWATCH_MAX];
    int count;
    unsigned generation;
} g_watch = { .mtx = PTHREAD_MUTEX_INITIALIZER };

int osiwatch_count(void)
{
    int n;
    pthread_mutex_lock(&g_watch.mtx);
    n = g_watch.count;
    pthread_mutex_unlock(&g_watch.mtx);
    return n;
}

int osiwatch_add(int space, const char *text)
{
    int idx = -1;

    if (!text || space < 0 || space > OSI_SPACE_CARD) return -1;
    while (isspace((unsigned char)*text)) text++;
    if (!*text) return -1;
    pthread_mutex_lock(&g_watch.mtx);
    if (g_watch.count < OSIWATCH_MAX) {
        size_t len;
        idx = g_watch.count++;
        snprintf(g_watch.text[idx], sizeof g_watch.text[idx], "%s", text);
        g_watch.space[idx] = (uint8_t)space;
        len = strlen(g_watch.text[idx]);
        while (len && isspace((unsigned char)g_watch.text[idx][len - 1]))
            g_watch.text[idx][--len] = '\0';
        g_watch.generation++;
    }
    pthread_mutex_unlock(&g_watch.mtx);
    return idx;
}

void osiwatch_remove(int index)
{
    pthread_mutex_lock(&g_watch.mtx);
    if (index >= 0 && index < g_watch.count) {
        memmove(g_watch.text[index], g_watch.text[index + 1],
                (size_t)(g_watch.count - index - 1) * sizeof g_watch.text[0]);
        memmove(&g_watch.space[index], &g_watch.space[index + 1],
                (size_t)(g_watch.count - index - 1) * sizeof g_watch.space[0]);
        g_watch.count--;
        g_watch.generation++;
    }
    pthread_mutex_unlock(&g_watch.mtx);
}

void osiwatch_clear(void)
{
    pthread_mutex_lock(&g_watch.mtx);
    g_watch.count = 0;
    g_watch.generation++;
    pthread_mutex_unlock(&g_watch.mtx);
}

/* Valid until the next change; the windows are single-threaded users. */
const char *osiwatch_text(int index)
{
    const char *found = NULL;
    pthread_mutex_lock(&g_watch.mtx);
    if (index >= 0 && index < g_watch.count) found = g_watch.text[index];
    pthread_mutex_unlock(&g_watch.mtx);
    return found;
}

int osiwatch_space(int index)
{
    int space = OSI_SPACE_CPU;
    pthread_mutex_lock(&g_watch.mtx);
    if (index >= 0 && index < g_watch.count) space = g_watch.space[index];
    pthread_mutex_unlock(&g_watch.mtx);
    return space;
}

unsigned osiwatch_generation(void)
{
    unsigned gen;
    pthread_mutex_lock(&g_watch.mtx);
    gen = g_watch.generation;
    pthread_mutex_unlock(&g_watch.mtx);
    return gen;
}

int osiwatch_range(osidebug *d, int index, uint32_t *low, uint32_t *high)
{
    char text[96];
    const char *text_ptr = osiwatch_text(index);

    if (!text_ptr) return 0;
    snprintf(text, sizeof text, "%s", text_ptr);
    return osisym_parse_range(d, osiwatch_space(index), text, low, high);
}

/* an address as the space writes it */
static int addr_text(osidebug *dbg, int space, uint32_t addr, char *dst, size_t size)
{
    switch (space) {
    case OSI_SPACE_VRAM:
    case OSI_SPACE_COLOR: {
        osidebug_video vid;
        osidebug_video_get(dbg, &vid);
        if (!vid.cols)
            vid.cols = 32;
        return snprintf(dst, size, "$%03X (row %u col %u)", addr, addr / (uint32_t)vid.cols,
                        addr % (uint32_t)vid.cols);
    }
    case OSI_SPACE_CARD:    return snprintf(dst, size, "$%04X", addr);
    default:                return snprintf(dst, size, "$%04X", addr);
    }
}

int osiwatch_format(osidebug *d, int index, char *dst, int dstsz)
{
    char text[96], where[40];
    uint32_t low, high;
    const char *watch = osiwatch_text(index);
    const int space = osiwatch_space(index);
    int len = 0, i;

    if (!dst || dstsz <= 0) return 0;
    dst[0] = '\0';
    if (!watch) return 0;
    snprintf(text, sizeof text, "%s", watch);
    if (!osisym_parse_range(d, space, text, &low, &high))
        return snprintf(dst, (size_t)dstsz, "%-14s ?", text);
    addr_text(d, space, low, where, sizeof where);
    len = snprintf(dst, (size_t)dstsz, "%-14s %s%s%s", text, space == OSI_SPACE_CPU ? "" : osimem_space_name(space),
                 space == OSI_SPACE_CPU ? "" : " ", where);
    if (len >= dstsz) return dstsz - 1;
    if (!osidebug_is_stopped(d))
        return len + snprintf(dst + len, (size_t)(dstsz - len), "  -");
    if (low == high) {
        uint8_t byte = 0;
        osidebug_read(d, space, low, &byte, 1);
        return len + snprintf(dst + len, (size_t)(dstsz - len), "  $%02X (%u)", byte, byte);
    }
    {
        char top[40];
        addr_text(d, space, high, top, sizeof top);
        len += snprintf(dst + len, (size_t)(dstsz - len), "-%s ", top);
    }
    for (i = 0; i < 8 && low + (uint32_t)i <= high && len < dstsz - 4; i++) {
        uint8_t byte = 0;
        osidebug_read(d, space, low + (uint32_t)i, &byte, 1);
        len += snprintf(dst + len, (size_t)(dstsz - len), " %02X", byte);
    }
    if (high - low >= 8 && len < dstsz - 4)
        len += snprintf(dst + len, (size_t)(dstsz - len), " ...");
    return len < dstsz ? len : dstsz - 1;
}

/* ---- search ------------------------------------------------------------------- */

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int osisearch_parse(int kind, const char *text, uint8_t *pat, int *count,
                    uint8_t *mask, int *flags)
{
    int cnt = 0;

    if (!text || !pat || !count || !mask || !flags) return 0;
    *mask = 0xFF;
    *flags = 0;
    if (kind == OSISEARCH_TEXT) {
        const char *cursor;
        for (cursor = text; *cursor && cnt < OSISEARCH_MAX; cursor++)
            pat[cnt++] = (uint8_t)*cursor;
        *flags = OSIDEBUG_SEARCH_NOCASE;
    } else {
        const char *cursor = text;
        while (*cursor) {
            int high, low;
            if (isspace((unsigned char)*cursor) || *cursor == ',') { cursor++; continue; }
            if (*cursor == '$') { cursor++; continue; }
            if (cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X')) { cursor += 2; continue; }
            high = hexval(*cursor);
            if (high < 0) return 0;
            low = hexval(cursor[1]);
            if (low < 0) { low = high; high = 0; cursor += 1; }   /* a lone digit is a byte */
            else cursor += 2;
            if (cnt >= OSISEARCH_MAX) break;
            pat[cnt++] = (uint8_t)(high << 4 | low);
        }
    }
    *count = cnt;
    return cnt > 0;
}

/* ---- breakpoint description ----------------------------------------------------- */

int osibp_describe(osidebug *d, const osidebug_breakpoint *b, char *dst,
                   int dstsz)
{
    char kinds[32] = "", label[48] = "";
    int len;

    if (!dst || dstsz <= 0) return 0;
    dst[0] = '\0';
    if (!b) return 0;
    if ((b->type & OSIDEBUG_BP_ACCESS) == OSIDEBUG_BP_ACCESS)
        snprintf(kinds, sizeof kinds, "Access");
    else if (b->type & OSIDEBUG_BP_READ)
        snprintf(kinds, sizeof kinds, "Read");
    else if (b->type & OSIDEBUG_BP_WRITE)
        snprintf(kinds, sizeof kinds, "Write");
    else
        snprintf(kinds, sizeof kinds, "Exec");
    osidebug_address_label(d, b->start, label, sizeof label);
    if (b->start == b->end)
        len = snprintf(dst, (size_t)dstsz, "%s  $%04X", kinds, b->start);
    else
        len = snprintf(dst, (size_t)dstsz, "%s  $%04X-$%04X", kinds, b->start, b->end);
    if (len >= dstsz) return dstsz - 1;
    if (len < dstsz && label[0])
        len += snprintf(dst + len, (size_t)(dstsz - len), " (%s)", label);
    if (len < dstsz && b->condition[0])
        len += snprintf(dst + len, (size_t)(dstsz - len), "  if %s", b->condition);
    return len < dstsz ? len : dstsz - 1;
}

/* ---- memory map labels ---------------------------------------------------------- */

int osimem_region_name(const osidebug_region *map, int count, uint16_t addr,
                       char *dst, int dstsz)
{
    int i;

    if (!dst || dstsz <= 0) return 0;
    dst[0] = '\0';
    for (i = 0; map && i < count; i++)
        if (addr >= map[i].low && addr <= map[i].high)
            return snprintf(dst, (size_t)dstsz, "%s", map[i].name);
    return 0;
}
