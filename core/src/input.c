/*
 * input.c -- the keyboard, the joysticks and BREAK from every source, typing
 * and paste, and the keyboard's names.
 *
 * Every target (a matrix key, a joystick contact, BREAK) is held by a set of
 * sources (session_internal.h's SRC_*: the keyboard, the Controllers window's
 * pointer, each gamepad's buttons and each one's stick), so letting go of one
 * never releases another. What they hold together goes to the host as the
 * matrix the C1P reads, the joysticks folded into their rows as the 600 board
 * wires them.
 *
 * Typing (key mode TYPING, and paste) turns characters into key taps the host
 * plays frame by frame: the key with the SHIFTs, CTRL and SHIFT LOCK the C1P
 * needs to make that character, after osiemu's typing table (src/cooked.c,
 * Copyright (c) 2024 Ivo van Poorten, BSD-2-Clause; see COMPLIANCE.md), which
 * works with the SYN600 monitor, BASIC and OS-65D. Letters follow the C1P's
 * own SHIFT LOCK: down (the default), they come out in capitals whatever the
 * host's Caps Lock, as a C1P owner types.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "session_internal.h"
#include "osidebug.h"
#include "host.h"

/* ---- the matrix's names ---- */

typedef struct {
    const char *name, *shifted;
} key_name_t;

/* MAME's osi600 rows (osi.cpp), active-low bit by bit. */
static const key_name_t s_keys[OSI_KEY_ROWS][OSI_KEY_COLS] = {
    {{"SHIFT LOCK", NULL}, {"RIGHT SHIFT", NULL}, {"LEFT SHIFT", NULL}, {NULL, NULL},
     {NULL, NULL}, {"ESC", NULL}, {"CTRL", NULL}, {"REPEAT", NULL}},
    {{NULL, NULL}, {"P", "@"}, {";", "+"}, {"/", "?"}, {"SPACE", NULL}, {"Z", NULL},
     {"A", NULL}, {"Q", NULL}},
    {{NULL, NULL}, {",", "<"}, {"M", "]"}, {"N", "^"}, {"B", NULL}, {"V", NULL}, {"C", NULL},
     {"X", NULL}},
    {{NULL, NULL}, {"K", "["}, {"J", NULL}, {"H", NULL}, {"G", NULL}, {"F", NULL}, {"D", NULL},
     {"S", NULL}},
    {{NULL, NULL}, {"I", NULL}, {"U", NULL}, {"Y", NULL}, {"T", NULL}, {"R", NULL}, {"E", NULL},
     {"W", NULL}},
    {{NULL, NULL}, {NULL, NULL}, {NULL, NULL}, {"RETURN", NULL}, {"LINE FEED", NULL},
     {"O", "_"}, {"L", "\\"}, {".", ">"}},
    {{NULL, NULL}, {NULL, NULL}, {"RUB OUT", NULL}, {"-", "="}, {":", "*"}, {"0", NULL},
     {"9", ")"}, {"8", "("}},
    {{NULL, NULL}, {"7", "'"}, {"6", "&"}, {"5", "%"}, {"4", "$"}, {"3", "#"}, {"2", "\""},
     {"1", "!"}},
};

const char *osi_key_name(int row, int col)
{
    if (row < 0 || row >= OSI_KEY_ROWS || col < 0 || col >= OSI_KEY_COLS)
        return NULL;
    return s_keys[row][col].name;
}

const char *osi_key_shifted(int row, int col)
{
    if (row < 0 || row >= OSI_KEY_ROWS || col < 0 || col >= OSI_KEY_COLS)
        return NULL;
    return s_keys[row][col].shifted;
}

int osi_target_valid(int target)
{
    if (target < 0 || target >= OSI_TARGET_COUNT)
        return 0;
    if (target < OSI_KEY_TARGETS)
        return osi_key_name(target / OSI_KEY_COLS, target % OSI_KEY_COLS) != NULL;
    return 1;
}

/* ---- the joysticks' wiring (osiemu's keyboard.c) ----
 * joystick 1 on row 7: up 4, down 3, right 2, left 1, fire 0
 * joystick 2 on row 4: fire 7, down 6, up 5, right 4, left 3 */
static const uint8_t s_joy_row[OSI_PLAYERS] = {7, 4};
static const uint8_t s_joy_bit[OSI_PLAYERS][OSI_JOY_PER_PORT] = {
    {0x10, 0x08, 0x02, 0x04, 0x01},
    {0x20, 0x40, 0x08, 0x10, 0x80},
};

/* ---- sources ---- */

void input_init(struct osisession *s)
{
    memset(s->src, 0, sizeof s->src);
    memset(s->pointer_joy, 0, sizeof s->pointer_joy);
}

static void push_locked(struct osisession *s)
{
    uint8_t m[8] = {0};
    for (int t = 0; t < OSI_KEY_TARGETS; t++)
        if (s->src[t] && t != OSI_TARGET_SHIFT_LOCK)
            m[t / OSI_KEY_COLS] |= (uint8_t)(1 << (t % OSI_KEY_COLS));
    for (int p = 0; p < OSI_PLAYERS; p++)
        for (int a = 0; a < OSI_JOY_PER_PORT; a++)
            if (s->src[OSI_TARGET_JOY(p, a)] || (s->pointer_joy[p] & (1u << a)))
                m[s_joy_row[p]] |= s_joy_bit[p][a];
    if (s->running)
    {
        osi_host_keys_set(m);
        osi_host_break_set(s->src[OSI_TARGET_BREAK] != 0);
    }
}

void input_clear(struct osisession *s)
{
    pthread_mutex_lock(&s->input_mtx);
    memset(s->src, 0, sizeof s->src);
    memset(s->pointer_joy, 0, sizeof s->pointer_joy);
    memset(s->held_keysym, 0, sizeof s->held_keysym);
    pthread_mutex_unlock(&s->input_mtx);
}

void input_after_power_cycle(struct osisession *s)
{
    pthread_mutex_lock(&s->input_mtx);
    push_locked(s);
    pthread_mutex_unlock(&s->input_mtx);
}

void input_stop(struct osisession *s)
{
    (void)s;
}

void input_set(struct osisession *s, int target, uint32_t source, int down)
{
    if (target < 0 || target >= OSI_TARGET_SYSACT(0))
        return;
    pthread_mutex_lock(&s->input_mtx);
    uint32_t was = s->src[target];
    if (down)
        s->src[target] |= source;
    else
        s->src[target] &= ~source;
    /* SHIFT LOCK latches: the first press from any source flips it */
    if (target == OSI_TARGET_SHIFT_LOCK && !was && s->src[target] && s->running)
        osi_host_shift_lock_toggle();
    push_locked(s);
    pthread_mutex_unlock(&s->input_mtx);
}

void osisession_press(osisession *s, int target, int down)
{
    if (!s->running || target < 0 || target >= OSI_TARGET_COUNT)
        return;
    if (target >= OSI_TARGET_SYSACT(0))
    {
        if (down)
            osisession_sysaction(s, target - OSI_TARGET_SYSACT(0));
        return;
    }
    input_set(s, target, SRC_KEYBOARD, down);
}

void osisession_pointer_press(osisession *s, int target, int down)
{
    if (!s->running || target < 0 || target >= OSI_TARGET_SYSACT(0))
        return;
    input_set(s, target, SRC_POINTER, down);
}

void osisession_pointer_joy(osisession *s, int port, unsigned mask)
{
    if (port < 0 || port >= OSI_PLAYERS)
        return;
    pthread_mutex_lock(&s->input_mtx);
    s->pointer_joy[port] = mask & ((1u << OSI_JOY_PER_PORT) - 1);
    push_locked(s);
    pthread_mutex_unlock(&s->input_mtx);
}

int osisession_target_held(osisession *s, int target)
{
    if (!s->running || target < 0 || target >= OSI_TARGET_COUNT)
        return 0;
    if (target == OSI_TARGET_SHIFT_LOCK)
        return osi_host_shift_lock();
    if (target < OSI_KEY_TARGETS)
    {
        uint8_t m[8];
        osi_host_matrix(m);
        return (m[target / OSI_KEY_COLS] >> (target % OSI_KEY_COLS)) & 1;
    }
    pthread_mutex_lock(&s->input_mtx);
    int held = s->src[target] != 0;
    if (target >= OSI_TARGET_JOY(0, 0) && target < OSI_TARGET_BREAK)
    {
        int p = (target - OSI_TARGET_JOY(0, 0)) / OSI_JOY_PER_PORT;
        int a = (target - OSI_TARGET_JOY(0, 0)) % OSI_JOY_PER_PORT;
        held |= (s->pointer_joy[p] >> a) & 1;
    }
    pthread_mutex_unlock(&s->input_mtx);
    return held;
}

int osisession_shift_lock(osisession *s)
{
    return s->running ? osi_host_shift_lock() : osisession_get_int(s, "shift_lock", 1);
}

void osisession_sysaction(osisession *s, int sysact)
{
    switch (sysact)
    {
    case OSI_SYSACT_DEBUG_STOP:
        if (s->running)
        {
            osidebug *d = osidebug_get(s);
            osidebug_attach(d);
            osidebug_stop(d);
        }
        break;
    case OSI_SYSACT_POWER_CYCLE:
        osisession_restart(s);
        break;
    default:
        break;
    }
}

void osisession_sysaction_post(osisession *s, int sysact)
{
    if (sysact < 0 || sysact >= OSI_SYSACT_COUNT)
        return;
    pthread_mutex_lock(&s->sysact_mtx);
    s->sysact_pending |= 1u << sysact;
    pthread_mutex_unlock(&s->sysact_mtx);
}

int osisession_sysaction_take(osisession *s, int *out)
{
    int found = 0;
    pthread_mutex_lock(&s->sysact_mtx);
    for (int i = 0; i < OSI_SYSACT_COUNT; i++)
    {
        if (s->sysact_pending & (1u << i))
        {
            s->sysact_pending &= ~(1u << i);
            if (out)
                *out = i;
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&s->sysact_mtx);
    return found;
}

void osisession_release_all(osisession *s)
{
    if (!s)
        return;
    pthread_mutex_lock(&s->input_mtx);
    memset(s->held_keysym, 0, sizeof s->held_keysym);
    for (int t = 0; t < OSI_TARGET_COUNT; t++)
        s->src[t] &= ~(SRC_KEYBOARD | SRC_POINTER);
    memset(s->pointer_joy, 0, sizeof s->pointer_joy);
    push_locked(s);
    pthread_mutex_unlock(&s->input_mtx);
}

void session_gamepad_press(struct osisession *s, int owner, int target, int down)
{
    if (!s->running || owner < 0 || owner >= OSI_MAX_PADS || target < 0 ||
        target >= OSI_TARGET_SYSACT(0))
        return;
    input_set(s, target, SRC_PAD(owner), down);
}

void session_gamepad_stick(struct osisession *s, int owner, int port, int act, int down)
{
    if (!s->running || owner < 0 || owner >= OSI_MAX_PADS || port < 0 || port >= OSI_PLAYERS ||
        act < 0 || act >= OSI_JOY_PER_PORT)
        return;
    input_set(s, OSI_TARGET_JOY(port, act), SRC_STICK(owner), down);
}

/* ---- typing ---- */

#define MOD_LOCK   0x01
#define MOD_RSHIFT 0x02
#define MOD_LSHIFT 0x04
#define MOD_CTRL   0x40
#define GAP_KEY    3      /* frames released after a tap */
#define GAP_LINE   18     /* after RETURN: BASIC tokenises the line */

typedef struct {
    int8_t row, col;
    uint8_t mods;
} chord_t;

/* osiemu's table for 32-127 (shift 1 = left, 2 = right, 3 = SHIFT LOCK),
 * with the characters MAME's natural keyboard adds where osiemu has none
 * ([ \ ] ^ _ as SHIFT on K L M N O with SHIFT LOCK down). Letters are
 * handled apart (the C1P's SHIFT LOCK decides). */
static chord_t chord_for(uint32_t ch, bool lock)
{
    static const struct { char c; int8_t row, col; uint8_t mods; } tab[] = {
        {' ', 1, 4, 0},
        {'!', 7, 7, MOD_RSHIFT}, {'"', 7, 6, MOD_RSHIFT}, {'#', 7, 5, MOD_RSHIFT},
        {'$', 7, 4, MOD_RSHIFT}, {'%', 7, 3, MOD_RSHIFT}, {'&', 7, 2, MOD_RSHIFT},
        {'\'', 7, 1, MOD_RSHIFT}, {'(', 6, 7, MOD_RSHIFT}, {')', 6, 6, MOD_RSHIFT},
        {'*', 6, 4, MOD_RSHIFT}, {'+', 1, 2, MOD_RSHIFT}, {',', 2, 1, MOD_LOCK},
        {'-', 6, 3, MOD_LOCK}, {'.', 5, 7, MOD_LOCK}, {'/', 1, 3, MOD_LOCK},
        {'0', 6, 5, MOD_LOCK}, {'1', 7, 7, MOD_LOCK}, {'2', 7, 6, MOD_LOCK},
        {'3', 7, 5, MOD_LOCK}, {'4', 7, 4, MOD_LOCK}, {'5', 7, 3, MOD_LOCK},
        {'6', 7, 2, MOD_LOCK}, {'7', 7, 1, MOD_LOCK}, {'8', 6, 7, MOD_LOCK},
        {'9', 6, 6, MOD_LOCK}, {':', 6, 4, MOD_LOCK}, {';', 1, 2, MOD_LOCK},
        {'<', 2, 1, MOD_RSHIFT}, {'=', 6, 3, MOD_RSHIFT}, {'>', 5, 7, MOD_RSHIFT},
        {'?', 1, 3, MOD_RSHIFT}, {'@', 6, 5, MOD_RSHIFT},
        {'[', 3, 1, MOD_LOCK | MOD_LSHIFT}, {'\\', 5, 6, MOD_LOCK | MOD_LSHIFT},
        {']', 2, 2, MOD_LOCK | MOD_LSHIFT}, {'^', 2, 3, MOD_LOCK | MOD_LSHIFT},
        {'_', 5, 5, MOD_LOCK | MOD_LSHIFT},
    };
    /* the letters' keys, A-Z */
    static const int8_t letter[26][2] = {
        {1, 6}, {2, 4}, {2, 6}, {3, 6}, {4, 6}, {3, 5}, {3, 4}, {3, 3}, {4, 1},
        {3, 2}, {3, 1}, {5, 6}, {2, 2}, {2, 3}, {5, 5}, {1, 1}, {1, 7}, {4, 5},
        {3, 7}, {4, 4}, {4, 2}, {2, 5}, {4, 7}, {2, 7}, {4, 3}, {1, 5},
    };
    chord_t none = {-1, -1, 0};
    if (ch >= 'a' && ch <= 'z')
    {
        const int8_t *k = letter[ch - 'a'];
        return (chord_t){k[0], k[1], (uint8_t)(lock ? MOD_LOCK : 0)};
    }
    if (ch >= 'A' && ch <= 'Z')
    {
        const int8_t *k = letter[ch - 'A'];
        return (chord_t){k[0], k[1], (uint8_t)(lock ? MOD_LOCK : MOD_LSHIFT)};
    }
    if (ch >= 1 && ch <= 26)         /* Ctrl+letter */
    {
        const int8_t *k = letter[ch - 1];
        return (chord_t){k[0], k[1], MOD_CTRL};
    }
    for (size_t i = 0; i < sizeof tab / sizeof tab[0]; i++)
        if ((uint32_t)(unsigned char)tab[i].c == ch)
            return (chord_t){tab[i].row, tab[i].col, tab[i].mods};
    switch (ch)
    {
    case '\r': case '\n': return (chord_t){5, 3, (uint8_t)(lock ? MOD_LOCK : 0)};
    case 0x1B: return (chord_t){0, 5, 0};                   /* ESC */
    case 0x7F: case 0x08: return (chord_t){6, 2, (uint8_t)(lock ? MOD_LOCK : 0)};  /* RUB OUT */
    case 0x0A + 0x100: return (chord_t){5, 4, 0};            /* LINE FEED */
    default: return none;
    }
}

#define CH_LINE_FEED (0x0A + 0x100)

static int type_chars(struct osisession *s, const uint32_t *chars, int n)
{
    osi_tap_t taps[256];
    int queued = 0;
    bool lock = osi_host_shift_lock();
    while (n > 0)
    {
        int m = n < (int)(sizeof taps / sizeof taps[0]) ? n : (int)(sizeof taps / sizeof taps[0]);
        int k = 0;
        for (int i = 0; i < m; i++)
        {
            chord_t c = chord_for(chars[i], lock);
            if (c.row < 0)
                continue;
            taps[k].row = (uint8_t)c.row;
            taps[k].col = (uint8_t)c.col;
            taps[k].mods = c.mods;
            taps[k].gap = (chars[i] == '\r' || chars[i] == '\n') ? GAP_LINE : GAP_KEY;
            k++;
        }
        int got = osi_host_type(taps, k);
        queued += got;
        if (got < k)
            break;
        chars += m;
        n -= m;
    }
    (void)s;
    return queued;
}

int osisession_paste(osisession *s, const char *utf8)
{
    if (!s->running || !utf8)
        return 0;
    size_t len = strlen(utf8);
    uint32_t *chars = malloc((len + 1) * sizeof *chars);
    if (!chars)
        return 0;
    int n = 0;
    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = (unsigned char)utf8[i];
        if (c >= 0x80)
        {
            /* skip the rest of a multi-byte character: the C1P has none */
            while (i + 1 < len && ((unsigned char)utf8[i + 1] & 0xC0) == 0x80)
                i++;
            continue;
        }
        if (c == '\r' && i + 1 < len && utf8[i + 1] == '\n')
            continue;               /* CR LF is one line end */
        if (c == '\t')
            c = ' ';
        chars[n++] = c;
    }
    int queued = type_chars(s, chars, n);
    free(chars);
    return queued;
}

int osisession_paste_pending(osisession *s)
{
    return s->running ? osi_host_type_pending() : 0;
}

void osisession_paste_cancel(osisession *s)
{
    if (s->running)
        osi_host_type_cancel();
}

void osisession_set_key_mode(osisession *s, int mode)
{
    if (mode < 0 || mode >= OSI_KEYMODE_COUNT)
        return;
    osisession_release_all(s);
    s->key_mode = mode;
    osisession_set_int(s, "key_mode", mode);
}

int osisession_key_mode(osisession *s)
{
    return s->key_mode;
}

/* A key the bindings drive: press it (once: auto-repeat is ignored) or
 * release what its press asserted. */
static int bound_key(struct osisession *s, uint32_t keysym, int down, bool keys_too)
{
    int target = osisession_target_for_key(s, keysym);
    if (target < 0)
        return 0;
    if (target >= OSI_TARGET_SYSACT(0))
        return 0;                       /* the frontend fires system actions */
    if (!keys_too && target < OSI_KEY_TARGETS)
        return 0;
    uint32_t folded = keysym >= 'A' && keysym <= 'Z' ? keysym + 32 : keysym;
    if (down)
    {
        if (s->held_keysym[target] == folded)
            return 1;
        s->held_keysym[target] = folded;
        osisession_press(s, target, 1);
        return 1;
    }
    int hit = 0;
    for (int t = 0; t < OSI_TARGET_COUNT; t++)
        if (s->held_keysym[t] == folded)
        {
            s->held_keysym[t] = 0;
            osisession_press(s, t, 0);
            hit = 1;
        }
    return hit;
}

int osisession_key_event(osisession *s, uint32_t keysym, uint32_t unicode, int down,
                         unsigned mods, int repeat)
{
    if (!s || !s->running)
        return 0;

    if (s->key_mode == OSI_KEYMODE_POSITIONAL)
    {
        if (repeat && down)
        {
            /* held already; the host's auto-repeat is the C1P's REPEAT key's job */
            int t = osisession_target_for_key(s, keysym);
            return t >= 0 && t < OSI_TARGET_SYSACT(0);
        }
        return bound_key(s, keysym, down, true);
    }

    /* TYPING: BREAK, the joysticks and the bound non-character keys first */
    if (bound_key(s, keysym, down, false))
        return 1;
    if (!down)
    {
        /* a character key's release: nothing to let go of, but consume it */
        return unicode != 0 || keysym == OSI_KEYSYM_RETURN || keysym == OSI_KEYSYM_KP_ENTER ||
               keysym == OSI_KEYSYM_BACKSPACE || keysym == OSI_KEYSYM_ESCAPE ||
               keysym == OSI_KEYSYM_DELETE;
    }
    uint32_t ch = 0;
    if ((mods & OSI_MOD_CTRL) && !(mods & (OSI_MOD_ALT | OSI_MOD_META)))
    {
        uint32_t k = keysym | 0x20;
        if (k >= 'a' && k <= 'z')
            ch = k - 'a' + 1;
        else
            return 0;                    /* Ctrl+anything else: the frontend's */
    }
    else if (mods & (OSI_MOD_ALT | OSI_MOD_META))
        return 0;
    else if (keysym == OSI_KEYSYM_RETURN || keysym == OSI_KEYSYM_KP_ENTER)
        ch = '\r';
    else if (keysym == OSI_KEYSYM_BACKSPACE || keysym == OSI_KEYSYM_DELETE)
        ch = 0x7F;
    else if (keysym == OSI_KEYSYM_ESCAPE)
        ch = 0x1B;
    else if (keysym == OSI_KEYSYM_INSERT)
        ch = CH_LINE_FEED;
    else if (unicode >= 0x20 && unicode < 0x7F)
        ch = unicode;
    else
        return 0;
    type_chars(s, &ch, 1);
    return 1;
}
