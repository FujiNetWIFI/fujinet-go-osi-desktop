/*
 * bindings -- the remappable key/gamepad table, the keyboard translator,
 * and every name the bindings editor and the settings store need.
 *
 * One flat target table (osisession.h's OSI_TARGET_* indices): the 64
 * positions of the keyboard matrix (the 53 with a key are bindable), the two
 * joysticks' five contacts, BREAK, then the session's own actions. Each
 * target holds at most one keysym and one gamepad button. Rebinding STEALS --
 * a key drives exactly one target, because one keystroke doing two things is
 * worse than losing the old binding: the second effect is invisible until it
 * matters.
 *
 * The keys' bindings are used in POSITIONAL key mode; in TYPING mode only the
 * joysticks', BREAK's and the system actions' are (input.c).
 *
 * Seeds its defaults LAZILY so the table is usable with no session behind
 * it: a unit test with no settings store gets the documented default map.
 * Persisted as one packed "bindings" key holding only the entries that
 * differ from the defaults ("<target>.k:<keysym>" / "<target>.b:<button>").
 *
 * Keysyms are X11's, folded to lower case before lookup so a binding made
 * with 'z' still fires while Shift is held for something else. The numeric
 * keypad's keys are NOT folded onto the main block's (player 2 lives there),
 * except its Enter, which is Enter.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hid_keys.h"
#include "session_internal.h"

typedef struct {
    uint32_t keysym;
    int button;
} slot;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static slot s_table[OSI_TARGET_COUNT];
static slot s_defaults[OSI_TARGET_COUNT];
static int s_seeded;
static struct osisession *s_store;   /* whose settings hold "bindings" */

/* ---- defaults ------------------------------------------------------------- */

static void seed_key(int target, uint32_t keysym)
{
    s_defaults[target].keysym = keysym;
}

static void seed_button(int target, int button)
{
    s_defaults[target].button = button;
}

/* The defaults, by position on a US host keyboard. The C1P's row of digits
 * is the host's, its ":" and "-" keys sit on the host's - and =, RUB OUT on
 * Backspace; ESC on Escape, LINE FEED on [, RETURN on Return, REPEAT on \;
 * CTRL on Ctrl, SHIFT LOCK on Caps Lock, the SHIFTs on the SHIFTs; the C1P's
 * ; , . / on the host's. BREAK is Pause (Break). Joystick 1 is the arrow keys
 * with Right Alt to fire. F1, F5, F7-F9, F11 and F12 are the family's window
 * and debugger keys and stay free of the machine.
 *
 * Gamepads: the D-pad and the left stick are a joystick's directions
 * (gamepad_sdl.c), South fires; a pad's buttons reach its own joystick. */
static void compute_defaults_locked(void)
{
    static const struct { int row, col; uint32_t key; } keys[] = {
        {0, 0, OSI_KEYSYM_CAPS_LOCK}, {0, 1, OSI_KEYSYM_RSHIFT}, {0, 2, OSI_KEYSYM_LSHIFT},
        {0, 5, OSI_KEYSYM_ESCAPE}, {0, 6, OSI_KEYSYM_LCTRL}, {0, 7, '\\'},
        {1, 1, 'p'}, {1, 2, ';'}, {1, 3, '/'}, {1, 4, OSI_KEYSYM_SPACE}, {1, 5, 'z'},
        {1, 6, 'a'}, {1, 7, 'q'},
        {2, 1, ','}, {2, 2, 'm'}, {2, 3, 'n'}, {2, 4, 'b'}, {2, 5, 'v'}, {2, 6, 'c'}, {2, 7, 'x'},
        {3, 1, 'k'}, {3, 2, 'j'}, {3, 3, 'h'}, {3, 4, 'g'}, {3, 5, 'f'}, {3, 6, 'd'}, {3, 7, 's'},
        {4, 1, 'i'}, {4, 2, 'u'}, {4, 3, 'y'}, {4, 4, 't'}, {4, 5, 'r'}, {4, 6, 'e'}, {4, 7, 'w'},
        {5, 3, OSI_KEYSYM_RETURN}, {5, 4, '['}, {5, 5, 'o'}, {5, 6, 'l'}, {5, 7, '.'},
        {6, 2, OSI_KEYSYM_BACKSPACE}, {6, 3, '='}, {6, 4, '-'}, {6, 5, '0'}, {6, 6, '9'},
        {6, 7, '8'},
        {7, 1, '7'}, {7, 2, '6'}, {7, 3, '5'}, {7, 4, '4'}, {7, 5, '3'}, {7, 6, '2'}, {7, 7, '1'},
    };
    static const uint32_t joy1[OSI_JOY_PER_PORT] = {
        OSI_KEYSYM_UP, OSI_KEYSYM_DOWN, OSI_KEYSYM_LEFT, OSI_KEYSYM_RIGHT, OSI_KEYSYM_RALT,
    };
    static const int pad[OSI_JOY_PER_PORT] = {
        OSI_PAD_BTN_DPAD_UP, OSI_PAD_BTN_DPAD_DOWN, OSI_PAD_BTN_DPAD_LEFT, OSI_PAD_BTN_DPAD_RIGHT,
        OSI_PAD_BTN_SOUTH,
    };

    for (int t = 0; t < OSI_TARGET_COUNT; t++) {
        s_defaults[t].keysym = 0;
        s_defaults[t].button = OSI_PAD_BTN_NONE;
    }
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        seed_key(OSI_TARGET_KEY(keys[i].row, keys[i].col), keys[i].key);
    for (int a = 0; a < OSI_JOY_PER_PORT; a++) {
        seed_key(OSI_TARGET_JOY(0, a), joy1[a]);
        seed_button(OSI_TARGET_JOY(0, a), pad[a]);
        seed_button(OSI_TARGET_JOY(1, a), pad[a]);
    }
    seed_key(OSI_TARGET_BREAK, OSI_KEYSYM_PAUSE);
}

static uint32_t fold(uint32_t keysym)
{
    if (keysym >= 'A' && keysym <= 'Z') return keysym + 32;
    if (keysym == OSI_KEYSYM_KP_ENTER) return OSI_KEYSYM_RETURN;
    return keysym;
}

/* ---- persistence ---------------------------------------------------------- */

static void apply_persisted_locked(const char *packed)
{
    const char *p = packed;
    while (p && *p) {
        int target = -1; char kind = 0; long value = 0;
        const char *end = strchr(p, ' ');
        if (sscanf(p, "%d.%c:%ld", &target, &kind, &value) == 3
            && target >= 0 && target < OSI_TARGET_COUNT) {
            if (kind == 'k') s_table[target].keysym = (uint32_t)value;
            else if (kind == 'b') s_table[target].button = (int)value;
        }
        if (!end) break;
        p = end + 1;
    }
}

static void pack_locked(char *out, size_t outsz)
{
    size_t len = 0;
    int t;
    out[0] = '\0';
    for (t = 0; t < OSI_TARGET_COUNT; t++) {
        if (s_table[t].keysym != s_defaults[t].keysym)
            len += (size_t)snprintf(out + len, outsz - len, "%s%d.k:%u",
                                    len ? " " : "", t, s_table[t].keysym);
        if (len >= outsz) break;
        if (s_table[t].button != s_defaults[t].button)
            len += (size_t)snprintf(out + len, outsz - len, "%s%d.b:%d",
                                    len ? " " : "", t, s_table[t].button);
        if (len >= outsz) break;
    }
}

static void persist_locked(void)
{
    char packed[8192];
    if (!s_store) return;
    pack_locked(packed, sizeof packed);
    osisession_set_str(s_store, "bindings", packed);
}

static void ensure_seeded_locked(void)
{
    if (s_seeded) return;
    compute_defaults_locked();
    memcpy(s_table, s_defaults, sizeof s_table);
    s_seeded = 1;
}

void bindings_init(struct osisession *s)
{
    pthread_mutex_lock(&s_lock);
    compute_defaults_locked();
    memcpy(s_table, s_defaults, sizeof s_table);
    s_seeded = 1;
    s_store = s;
    if (s)
        apply_persisted_locked(osisession_get_str(s, "bindings", ""));
    pthread_mutex_unlock(&s_lock);
}

/* ---- lookups -------------------------------------------------------------- */

static int target_for_key_locked(uint32_t keysym)
{
    int t;
    if (!keysym) return -1;
    for (t = 0; t < OSI_TARGET_COUNT; t++)
        if (s_table[t].keysym == keysym) return t;
    return -1;
}

int osisession_target_for_key(osisession *s, uint32_t keysym)
{
    int t;
    (void)s;
    pthread_mutex_lock(&s_lock);
    ensure_seeded_locked();
    t = target_for_key_locked(fold(keysym));
    pthread_mutex_unlock(&s_lock);
    return t;
}

/* The joystick a target belongs to, or -1 for the machine-wide ones (keys,
 * BREAK, the actions). */
static int target_port(int t)
{
    if (t >= OSI_TARGET_JOY(0, 0) && t < OSI_TARGET_BREAK)
        return (t - OSI_TARGET_JOY(0, 0)) / OSI_JOY_PER_PORT;
    return -1;
}

/* Gamepad buttons are scoped to the pad's joystick: the same button index is
 * free to mean different things on the two, so only that joystick's targets
 * and the machine-wide ones are searched. */
int osisession_target_for_button(osisession *s, int port, int button)
{
    int t, found = -1;
    (void)s;
    if (button == OSI_PAD_BTN_NONE) return -1;
    pthread_mutex_lock(&s_lock);
    ensure_seeded_locked();
    if (port < 0 || port >= OSI_PLAYERS) port = 0;
    for (t = 0; t < OSI_JOY_PER_PORT; t++)
        if (s_table[OSI_TARGET_JOY(port, t)].button == button) {
            found = OSI_TARGET_JOY(port, t);
            break;
        }
    if (found < 0)
        for (t = 0; t < OSI_TARGET_COUNT; t++)
            if (target_port(t) < 0 && s_table[t].button == button) { found = t; break; }
    pthread_mutex_unlock(&s_lock);
    return found;
}

osi_binding osisession_binding_get(osisession *s, int target)
{
    osi_binding b = { 0, OSI_PAD_BTN_NONE };
    (void)s;
    if (target < 0 || target >= OSI_TARGET_COUNT) return b;
    pthread_mutex_lock(&s_lock);
    ensure_seeded_locked();
    b.keysym = s_table[target].keysym;
    b.button = s_table[target].button;
    pthread_mutex_unlock(&s_lock);
    return b;
}

/* A key may legitimately drive several targets (two players' controls can
 * be put on one key by hand). An explicit rebinding is the user saying
 * "this key does exactly this", so it displaces every holder -- and names
 * them all, comma-separated, so nothing is lost silently. */
static void describe_stolen(const int *victims, int nvictims, char *stolen,
                            int stolensz)
{
    int i, len = 0;
    if (!stolen || stolensz <= 0) return;
    stolen[0] = '\0';
    for (i = 0; i < nvictims && len < stolensz; i++)
        len += snprintf(stolen + len, (size_t)(stolensz - len), "%s%s",
                        i ? ", " : "", osi_target_name(victims[i]));
}

void osisession_binding_set_key(osisession *s, int target, uint32_t keysym,
                                  char *stolen, int stolensz)
{
    int victims[OSI_TARGET_COUNT], nvictims = 0, t;
    (void)s;
    if (target < 0 || target >= OSI_TARGET_COUNT) return;
    keysym = fold(keysym);
    pthread_mutex_lock(&s_lock);
    ensure_seeded_locked();
    if (keysym) {
        for (t = 0; t < OSI_TARGET_COUNT; t++)
            if (t != target && s_table[t].keysym == keysym) {
                s_table[t].keysym = 0;
                victims[nvictims++] = t;
            }
    }
    s_table[target].keysym = keysym;
    persist_locked();
    pthread_mutex_unlock(&s_lock);
    describe_stolen(victims, nvictims, stolen, stolensz);
}

void osisession_binding_set_button(osisession *s, int target, int button,
                                     char *stolen, int stolensz)
{
    int victims[OSI_TARGET_COUNT], nvictims = 0, t;
    int port = target_port(target);
    (void)s;
    if (target < 0 || target >= OSI_TARGET_COUNT) return;
    pthread_mutex_lock(&s_lock);
    ensure_seeded_locked();
    if (button != OSI_PAD_BTN_NONE) {
        for (t = 0; t < OSI_TARGET_COUNT; t++) {
            int tport = target_port(t);
            /* steal only within the same scope: this joystick, or the
             * machine-wide targets, which every pad reaches */
            if (t != target && s_table[t].button == button
                && (tport == port || tport < 0 || port < 0)) {
                s_table[t].button = OSI_PAD_BTN_NONE;
                victims[nvictims++] = t;
            }
        }
    }
    s_table[target].button = button;
    persist_locked();
    pthread_mutex_unlock(&s_lock);
    describe_stolen(victims, nvictims, stolen, stolensz);
}

void osisession_bindings_reset(osisession *s)
{
    (void)s;
    pthread_mutex_lock(&s_lock);
    compute_defaults_locked();
    memcpy(s_table, s_defaults, sizeof s_table);
    s_seeded = 1;
    if (s_store) osisession_set_str(s_store, "bindings", "");
    pthread_mutex_unlock(&s_lock);
}

/* ---- names ---------------------------------------------------------------- */

static const char *const joy_names[OSI_JOY_PER_PORT] = {
    "Up", "Down", "Left", "Right", "Fire",
};
static const char *const sysact_names[OSI_SYSACT_COUNT] = {
    "Debugger Stop", "Power Cycle",
};

const char *osi_target_name(int target)
{
    static char buf[64];
    if (!osi_target_valid(target)) return "";
    if (target < OSI_KEY_TARGETS) {
        snprintf(buf, sizeof buf, "Key: %s",
                 osi_key_name(target / OSI_KEY_COLS, target % OSI_KEY_COLS));
        return buf;
    }
    if (target < OSI_TARGET_BREAK) {
        int j = target - OSI_TARGET_JOY(0, 0);
        snprintf(buf, sizeof buf, "Joystick %d: %s", j / OSI_JOY_PER_PORT + 1,
                 joy_names[j % OSI_JOY_PER_PORT]);
        return buf;
    }
    if (target == OSI_TARGET_BREAK) return "BREAK";
    return sysact_names[target - OSI_TARGET_SYSACT(0)];
}

const char *osi_target_short_name(int target)
{
    if (!osi_target_valid(target)) return "";
    if (target < OSI_KEY_TARGETS)
        return osi_key_name(target / OSI_KEY_COLS, target % OSI_KEY_COLS);
    if (target < OSI_TARGET_BREAK)
        return joy_names[(target - OSI_TARGET_JOY(0, 0)) % OSI_JOY_PER_PORT];
    if (target == OSI_TARGET_BREAK) return "BREAK";
    return sysact_names[target - OSI_TARGET_SYSACT(0)];
}

static const char *const pad_button_names[OSI_PAD_BTN_COUNT] = {
    "A", "B", "X", "Y", "Back", "Guide", "Start", "Left Stick", "Right Stick",
    "Left Shoulder", "Right Shoulder", "D-pad Up", "D-pad Down", "D-pad Left",
    "D-pad Right", "Left Trigger", "Right Trigger",
};

const char *osi_pad_button_name(int button)
{
    static char buf[32];
    if (OSI_PAD_BTN_IS_NAMED(button)) return pad_button_names[button];
    if (OSI_PAD_BTN_IS_RAW(button)) {
        snprintf(buf, sizeof buf, "Button %d", button - OSI_PAD_BTN_RAW_BASE);
        return buf;
    }
    if (OSI_PAD_BTN_IS_HAT(button)) {
        static const char *const dirs[OSI_PAD_HAT_DIRS] =
            { "Up", "Up-Right", "Right", "Down-Right", "Down", "Down-Left",
              "Left", "Up-Left" };
        int h = (button - OSI_PAD_HAT_BASE) / OSI_PAD_HAT_DIRS;
        int d = (button - OSI_PAD_HAT_BASE) % OSI_PAD_HAT_DIRS;
        snprintf(buf, sizeof buf, "Hat %d %s", h, dirs[d]);
        return buf;
    }
    return "";
}

int osisession_keysym_name(uint32_t keysym, char *dst, int dstsz)
{
    const char *name = NULL;
    if (!dst || dstsz <= 0) return 0;
    switch (keysym) {
    case 0: name = ""; break;
    case OSI_KEYSYM_UP: name = "Up"; break;
    case OSI_KEYSYM_DOWN: name = "Down"; break;
    case OSI_KEYSYM_LEFT: name = "Left"; break;
    case OSI_KEYSYM_RIGHT: name = "Right"; break;
    case OSI_KEYSYM_ESCAPE: name = "Escape"; break;
    case OSI_KEYSYM_RETURN: name = "Return"; break;
    case OSI_KEYSYM_BACKSPACE: name = "Backspace"; break;
    case OSI_KEYSYM_TAB: name = "Tab"; break;
    case OSI_KEYSYM_SPACE: name = "Space"; break;
    case OSI_KEYSYM_LSHIFT: name = "Left Shift"; break;
    case OSI_KEYSYM_RSHIFT: name = "Right Shift"; break;
    case OSI_KEYSYM_LCTRL: name = "Left Ctrl"; break;
    case OSI_KEYSYM_RCTRL: name = "Right Ctrl"; break;
    case OSI_KEYSYM_LALT: name = "Left Alt"; break;
    case OSI_KEYSYM_RALT: name = "Right Alt"; break;
    case OSI_KEYSYM_KP_ENTER: name = "Keypad Enter"; break;
    case OSI_KEYSYM_KP_MULTIPLY: name = "Keypad *"; break;
    case OSI_KEYSYM_KP_DIVIDE: name = "Keypad /"; break;
    case OSI_KEYSYM_KP_PERIOD: name = "Keypad ."; break;
    case 0xffab: name = "Keypad +"; break;
    case 0xffad: name = "Keypad -"; break;
    case 0xffff: name = "Delete"; break;
    case 0xff63: name = "Insert"; break;
    case 0xff50: name = "Home"; break;
    case 0xff57: name = "End"; break;
    case 0xff55: name = "Page Up"; break;
    case 0xff56: name = "Page Down"; break;
    case 0xffe5: name = "Caps Lock"; break;
    case 0xff13: name = "Pause"; break;
    default: break;
    }
    if (name) return snprintf(dst, (size_t)dstsz, "%s", name);
    if (keysym >= OSI_KEYSYM_F1 && keysym <= OSI_KEYSYM_F12)
        return snprintf(dst, (size_t)dstsz, "F%u", keysym - OSI_KEYSYM_F1 + 1);
    if (keysym >= OSI_KEYSYM_KP_0 && keysym <= OSI_KEYSYM_KP_9)
        return snprintf(dst, (size_t)dstsz, "Keypad %u", keysym - OSI_KEYSYM_KP_0);
    if (keysym >= 0x21 && keysym <= 0x7e) {
        char c = (char)keysym;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        return snprintf(dst, (size_t)dstsz, "%c", c);
    }
    if (keysym >= OSISESSION_KEYSYM_HID_BASE
        && keysym <= OSISESSION_KEYSYM_HID_BASE + OSISESSION_HID_USAGE_MAX) {
        const char *hid = osi_hid_usage_name(keysym - OSISESSION_KEYSYM_HID_BASE);
        if (hid) return snprintf(dst, (size_t)dstsz, "%s", hid);
        return snprintf(dst, (size_t)dstsz, "HID 0x%02X",
                        (unsigned)(keysym - OSISESSION_KEYSYM_HID_BASE));
    }
    return snprintf(dst, (size_t)dstsz, "Key 0x%X", keysym);
}

/* ---- the system actions' keys ------------------------------------------- */

int osisession_key_sysaction(osisession *s, uint32_t keysym)
{
    int t;
    t = osisession_target_for_key(s, keysym);
    if (t < OSI_TARGET_SYSACT(0)) return -1;
    return t - OSI_TARGET_SYSACT(0);
}
