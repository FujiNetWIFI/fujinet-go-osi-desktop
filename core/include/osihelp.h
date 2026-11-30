/*
 * osihelp -- the app's Help: data/help/help.md, built in by
 * tools/help/make-help.py as topics of blocks of styled spans, which every
 * frontend lays out with its own toolkit.
 *
 * A frontend shows the blocks whose platforms include its own bit. Ids are
 * GitHub's heading slugs ("controllers-and-keys"); a Help button names a
 * context instead ("prefs/Machine", "debugger/cpu"), which stays put when a
 * heading is renamed. Everything here is constant data and reentrant.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef OSIHELP_H
#define OSIHELP_H

#ifdef __cplusplus
extern "C" {
#endif

enum {
    OSIHELP_GNOME = 1, OSIHELP_KDE = 2, OSIHELP_WINDOWS = 4, OSIHELP_MACOS = 8
};

typedef enum {
    OSIHELP_H2 = 0, OSIHELP_H3,
    OSIHELP_PARA,
    OSIHELP_BULLET, OSIHELP_BULLET2,    /* "- " and "  - " */
    OSIHELP_NUMBERED,                     /* a step; number is its own */
    OSIHELP_NOTE,
    OSIHELP_PRE,                          /* one TEXT span, lines as they are */
    OSIHELP_TABLE_HEAD,                   /* starts a table; its rows follow */
    OSIHELP_TABLE_ROW
} osihelp_block_kind;

typedef enum {
    OSIHELP_TEXT = 0, OSIHELP_BOLD, OSIHELP_ITALIC, OSIHELP_CODE,
    OSIHELP_KBD,                          /* keys; mac_text is the Mac's */
    OSIHELP_LINK,                         /* target "#slug" or a URL */
    OSIHELP_CELL                          /* tables: the next column starts */
} osihelp_span_kind;

typedef struct {
    int kind;
    const char *text;                       /* UTF-8 */
    const char *mac_text;                   /* KBD on macOS, or NULL: text */
    const char *target;
} osihelp_span;

typedef struct {
    int kind;
    unsigned platforms;                     /* OSIHELP_* bits */
    int number;
    const char *id;                         /* headings: the slug */
    const char *context;                    /* headings: or NULL */
    const osihelp_span *spans;            /* headings: one TEXT span */
    int nspans;
    /* Tables: the width of each column but the last, in ems, for frontends
     * that set tab stops (the last column wraps under itself). */
    const unsigned char *col_em;
    int ncol_em;
} osihelp_block;

typedef struct {
    const char *id;
    const char *title;
    const char *context;                    /* or NULL */
    const osihelp_block *blocks;
    int nblocks;
} osihelp_topic;

int osihelp_topic_count(void);
const osihelp_topic *osihelp_topic_at(int t);

/* "slug", "#slug" or a context: its topic, and the heading's block (-1 for
 * the topic itself). 0, or -1 if there is none. */
int osihelp_find(const char *id, int *topic, int *block);

/* The span's text as platform shows it. */
const char *osihelp_span_text(const osihelp_span *sp, unsigned platform);

/* A heading block's text. */
const char *osihelp_heading(const osihelp_block *b);

/* The block after the section headed by block (the next heading at its
 * level or above, or the topic's end); -1: the whole topic. */
int osihelp_section_end(int topic, int block);

/* The section headed by block (-1: from the topic's title) as text on
 * platform: a line per block, cells separated by " | ". Returns its length
 * (truncated to dstsz - 1). */
int osihelp_plain_text(unsigned platform, int topic, int block, char *dst, int dstsz);

/* Sections that have every word of query (case-insensitive), best first:
 * where it is in a title, then how often. block -1 is a topic's start, up
 * to its first heading. Returns how many were written. */
typedef struct {
    int topic, block, score;
} osihelp_hit;
int osihelp_search(unsigned platform, const char *query, osihelp_hit *out, int max);

/* The first match of a word of query in text at byte from or after: where
 * it starts and its length, for highlighting. 1, or 0 if there is none. */
int osihelp_match(const char *text, const char *query, int from, int *start, int *len);

#ifdef __cplusplus
}
#endif

#endif /* OSIHELP_H */
