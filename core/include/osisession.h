/*
 * osisession -- the toolkit-agnostic desktop session for FujiNet Go OSI.
 *
 * Owns the emulator (an Ohio Scientific Challenger 1P -- the Model 600 board,
 * its NMOS 6502, the optional Model 630 colour/I/O expander -- on its own paced
 * thread, see core/osi/host.h), the FujiNet card on J1 (24K RAM, the Model
 * 610's floppy controller and the FujiNet pipe), the SDL audio and gamepad
 * backends, the in-process FujiNet runtime, the shared settings store, the
 * remappable key/pad bindings and the media path layout. The C1P's ROMs are
 * built in (see COMPLIANCE.md).
 *
 * Frontends (GTK4, Qt6, AppKit, Win32) drive this API and do only windowing,
 * painting and event translation. A frontend that needs something which is
 * not one of those three things belongs here instead.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OSISESSION_H
#define OSISESSION_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The picture is the part of the 600's 512 x 256 raster the "display_area"
 * setting shows (osi_area). Its size is fixed while a session runs (both
 * screen modes show the same 384 x 192 on a TV); osisession_frame_size says
 * what it is. Buffers for osisession_copy_frame must hold the maximum. */
#define OSISESSION_FB_MAX_WIDTH  512
#define OSISESSION_FB_MAX_HEIGHT 256

/* FujiNet's BoIP listener and its web admin UI. High ports of this app's own
 * so a standalone fujinet-pc, or a sibling FujiNet Go app, never collides:
 * ADAM uses 65216/65214, Apple II 1985/64001, CoCo 65504/64002,
 * Intellivision 65503/64003, MSX 65505/64003, Astrocade 11500/11501,
 * ColecoVision 11502/11503, Atari 2600 11504/11505, NES 11506/11507, SMS
 * 11508/11509, Atari 7800 11510/11511, H89 11512/11513, Atari 800
 * 11514/11515, MS-DOS 11516/11517, Studio II 11518/11519, Odyssey 2
 * 11520/11521, Arcadia 2001 11522/11523, Atari 5200 11524/11525, Channel F
 * 11526/11527; the firmware's MAME rig for the C1P uses 1960.
 *
 * Direction: FujiNet LISTENS and the card dials in, as on every sibling. */
#define OSISESSION_BOIP_PORT  11528
#define OSISESSION_WEBUI_PORT 11529

/* The host audio device rate (mono, mirrored to both channels). */
#define OSISESSION_AUDIO_RATE 48000

/* The accent colour every frontend uses for its highlights (the Map target,
 * held keys, the debugger's current line, the FujiNet status dot): the
 * aluminium of the C1P's nameplate and the icon's disc (#75859E), which shows
 * against both the putty deck and the black keys. Dark text sits on it; on
 * light themes a frontend that draws text in the accent uses the darker
 * variant. */
#define OSISESSION_ACCENT_RGB      0x75859E
#define OSISESSION_ACCENT_DARK_RGB 0x4C5767

/* ---- the machines (setting "machine") ----
 * Both are the Model 600 board in the C1P's case, 0.98304 MHz (or the common
 * 1.966 MHz speed-up), exactly 60 frames a second.
 *   SERIES2: the 600 rev D: $D800 selects 32 x 32 or 64 x 16 characters,
 *            enables the 630's colour and the 8-bit DAC on $DF00. The default.
 *   SERIES1: the 600 rev B (also the Superboard II): 32 x 32 only, no $D800,
 *            a 4-bit DAC on the keyboard port (setting "series1_dac"). */
typedef enum {
    OSI_MACHINE_C1P_SERIES2 = 0,
    OSI_MACHINE_C1P_SERIES1,
    OSI_MACHINE_COUNT
} osi_machine;
const char *osi_machine_name(int machine);      /* "Challenger 1P (Series II)" */

/* ---- the display ----
 * What part of the raster shows ("display_area"):
 *   TV:   what the C1P's TV shows -- 24 x 24 characters from $D085 in 32 x 32
 *         mode, 48 x 12 from $D08B in 64 x 16 (384 x 192 either way).
 *   SB3:  the Superboard III's 32 x 28 from $D080 (512 x 224).
 *   FULL: the whole screen memory, blanking and all (512 x 256). */
typedef enum {
    OSI_AREA_TV = 0,
    OSI_AREA_SB3,
    OSI_AREA_FULL,
    OSI_AREA_COUNT
} osi_area;
const char *osi_area_name(int area);

/* Monochrome ("phosphor"), when no 630 colour is on. */
typedef enum {
    OSI_PHOSPHOR_WHITE = 0,
    OSI_PHOSPHOR_GREEN,
    OSI_PHOSPHOR_AMBER,
    OSI_PHOSPHOR_COUNT
} osi_phosphor;
const char *osi_phosphor_name(int phosphor);

/* The picture's shape, width : height, for the "aspect" setting: 0 the TV's
 * (a 4:3 set showing the area), 1 square dots. */
void osisession_display_aspect(int area, int square_pixels, int *num, int *den);

typedef struct osisession osisession;
typedef struct osidebug osidebug;

/* All members optional (NULL = default).
 *  config_dir:  default $XDG_CONFIG_HOME/fujinet-go-osi
 *  data_dir:    default $XDG_DATA_HOME/fujinet-go-osi
 *  fujinet_lib: path to libfujinet.so/.dylib/.dll; default searches
 *               $FUJINET_LIB, the executable's directory, the install
 *               libdir, then tools/fujinet/work/out. "" disables FujiNet.
 *  fujinet_runtime_src: directory holding the pristine fnconfig.ini + data/
 *               + SD/ used to provision the user's runtime tree on first
 *               start (a macOS app passes its bundle's runtime dir). */
typedef struct {
    const char *config_dir;
    const char *data_dir;
    const char *fujinet_lib;
    const char *fujinet_runtime_src;
} osisession_paths;

osisession *osisession_new(const osisession_paths *paths);
void osisession_free(osisession *s);

/* ---- settings (shared INI; one store for every frontend of this target) --- */
int         osisession_get_int(osisession *s, const char *key, int def);
void        osisession_set_int(osisession *s, const char *key, int value);
const char *osisession_get_str(osisession *s, const char *key, const char *def);
void        osisession_set_str(osisession *s, const char *key, const char *value);
void        osisession_settings_flush(osisession *s);

/* ---- lifecycle ------------------------------------------------------------ */
typedef struct {
    int machine;              /* osi_machine                          "machine" */
    int ram_kb;               /* the 600's own RAM: 4 or 8             "ram_kb" */
    int cpu_fast;             /* 1.966 MHz instead of 0.983            "cpu_fast" */
    int basic_fixed;          /* the fixed $B000 BASIC ROM             "basic_fixed" */
    int has630;               /* a Model 630 (Series II only)          "has630" */
    int series1_dac;          /* the Series I's 4-bit DAC heard        "series1_dac" */
    int area;                 /* osi_area                              "display_area" */
    int phosphor;             /* osi_phosphor                          "phosphor" */
    int card;                 /* the FujiNet card on J1                "card" */
    int card_ram;             /* its DIP switch: the 24K RAM           "card_ram" */
    int card_floppy;          /* its DIP switch: the floppy            "card_floppy" */
    int boot_fujinet;         /* type D at the D/C/W/M? prompt         "boot_fujinet" */
    int enable_fujinet;       /* start the in-process FujiNet          "enable_fujinet" */
    int external_fujinet;     /* don't; dial boip_connect instead      "fujinet_external" */
    const char *boip_connect; /* "host:port" or "port"; NULL/"" = 127.0.0.1:11528
                                                                       "fujinet_external_addr" */
    int enable_audio;         /* open the SDL audio device             "enable_audio" */
    int enable_gamepad;       /* start the SDL gamepad thread          "enable_gamepad" */
} osisession_start_opts;

/* Fills opts from the settings store (the keys above). */
void osisession_default_opts(osisession *s, osisession_start_opts *opts);

/* Starts FujiNet (if enabled), then powers the C1P on. FujiNet listens and
 * the card dials in, so the listener comes up first. Returns 0, or -1 with
 * osisession_last_error() set. FujiNet failing to start is NOT fatal: the
 * machine boots with the card reporting the link down. */
int  osisession_start(osisession *s, const osisession_start_opts *opts);
void osisession_stop(osisession *s);
int  osisession_is_running(const osisession *s);
const char *osisession_last_error(const osisession *s);
/* Power-cycle with the current settings (stop + default_opts + start): what
 * Preferences does after a machine option changes, and Machine > Power
 * Cycle. The card puts CONFIG back in slot 1, as at power-on. */
int  osisession_restart(osisession *s);

/* BREAK: the 6502's reset, pressed for a few frames (the menus and the
 * Controllers window; the bound key holds it as long as it is down). The
 * ROM then asks D/C/W/M?: D boots the disk in drive A (the FujiNet's slot
 * 1), C cold-starts BASIC, W warm-starts it, M is the monitor. */
void osisession_break(osisession *s);
/* Pause/resume the machine (the debugger's Run/Stop is separate). */
void osisession_set_paused(osisession *s, int paused);
int  osisession_is_paused(const osisession *s);

/* ---- video ---------------------------------------------------------------
 * copy_frame copies the latest frame into dst (w * h uint32 XRGB8888 pixels,
 * rows packed, w and h from osisession_frame_size) iff its serial differs
 * from *serial_inout, updates it and returns 1; returns 0 when unchanged. */
int  osisession_copy_frame(osisession *s, uint32_t *dst, uint64_t *serial_inout);
void osisession_frame_size(osisession *s, int *w, int *h);
typedef void (*osisession_frame_cb)(void *ctx);
/* cb(ctx) runs on the machine thread after each new frame is published. Keep
 * it quick; NULL stops the calls and waits for one in flight. */
void osisession_set_frame_callback(osisession *s, osisession_frame_cb cb, void *ctx);
uint64_t osisession_frame_count(osisession *s);
int  osisession_refresh_rate(osisession *s);            /* 60 */
/* Feed the UI's frame-clock ticks (CLOCK_MONOTONIC ns) to phase-lock. */
void osisession_notify_vsync(osisession *s, int64_t frame_time_ns);
/* The characters in the visible area as UTF-8 text, one line per row
 * (trailing spaces trimmed; glyphs with no text equivalent become '.').
 * Returns the length. */
int  osisession_screen_text(osisession *s, char *dst, int dstsz);

/* ---- audio ---------------------------------------------------------------- */
int  osisession_render_audio(osisession *s, float *out, int nframes);
void osisession_set_volume(osisession *s, int percent);

/* ---- the keyboard ----------------------------------------------------------
 * The C1P's keyboard is MAME's 8 x 8 matrix: row r (0-7) is selected by a 0 in
 * bit r of $DF00, a held key reads as a 0 in its column bit c. Each key is
 * the target OSI_TARGET_KEY(r, c); osi_key_name(r, c) names it ("Q", "RUB
 * OUT"), NULL for a matrix position with no key. Row 0 holds the modifiers. */
#define OSI_KEY_ROWS 8
#define OSI_KEY_COLS 8
#define OSI_TARGET_SHIFT_LOCK OSI_TARGET_KEY(0, 0)   /* latching: each press toggles it */
#define OSI_TARGET_RSHIFT     OSI_TARGET_KEY(0, 1)
#define OSI_TARGET_LSHIFT     OSI_TARGET_KEY(0, 2)
#define OSI_TARGET_ESC        OSI_TARGET_KEY(0, 5)
#define OSI_TARGET_CTRL       OSI_TARGET_KEY(0, 6)
#define OSI_TARGET_REPEAT     OSI_TARGET_KEY(0, 7)
#define OSI_TARGET_RETURN     OSI_TARGET_KEY(5, 3)
#define OSI_TARGET_LINE_FEED  OSI_TARGET_KEY(5, 4)
#define OSI_TARGET_RUB_OUT    OSI_TARGET_KEY(6, 2)
#define OSI_TARGET_SPACE      OSI_TARGET_KEY(1, 4)
const char *osi_key_name(int row, int col);
/* What the key prints shifted (or NULL): "!" for 1, "+" for ";". */
const char *osi_key_shifted(int row, int col);

/* The two joysticks, wired into the matrix as on the 600 board: joystick 1 on
 * row 7, joystick 2 on row 4 (osiemu's wiring). Holding a direction is the
 * same as holding the key it shares the wire with. */
typedef enum {
    OSI_JOY_UP = 0,
    OSI_JOY_DOWN,
    OSI_JOY_LEFT,
    OSI_JOY_RIGHT,
    OSI_JOY_FIRE,
    OSI_JOY_PER_PORT
} osi_joy;
#define OSI_PLAYERS 2

typedef enum {
    OSI_SYSACT_DEBUG_STOP = 0,        /* stop in the debugger */
    OSI_SYSACT_POWER_CYCLE,           /* Machine > Power Cycle */
    OSI_SYSACT_COUNT
} osi_sysaction;

#define OSI_KEY_TARGETS            (OSI_KEY_ROWS * OSI_KEY_COLS)
#define OSI_TARGET_KEY(row, col)   ((row) * OSI_KEY_COLS + (col))
#define OSI_TARGET_JOY(port, act)  (OSI_KEY_TARGETS + (port) * OSI_JOY_PER_PORT + (act))
#define OSI_TARGET_BREAK           (OSI_KEY_TARGETS + OSI_PLAYERS * OSI_JOY_PER_PORT)
#define OSI_TARGET_SYSACT(sa)      (OSI_TARGET_BREAK + 1 + (sa))
#define OSI_TARGET_COUNT           (OSI_TARGET_BREAK + 1 + OSI_SYSACT_COUNT)
/* 1 for a target that exists (a matrix position with a key, a joystick
 * contact, BREAK, a system action). */
int osi_target_valid(int target);

/* Apply one target directly, as the keyboard's source (press/release). A
 * system action target is reported through osisession_sysaction instead. */
void osisession_press(osisession *s, int target, int down);
void osisession_sysaction(osisession *s, int sysact);
/* Release everything the keyboard holds (focus loss). */
void osisession_release_all(osisession *s);
/* Whether the machine sees the target held now, from any source (the
 * Controllers window's highlights). SHIFT LOCK reads as its latch. */
int  osisession_target_held(osisession *s, int target);
/* The Controllers window's pointer, a source of its own: press/release a
 * target with the mouse (SHIFT LOCK toggles on press). */
void osisession_pointer_press(osisession *s, int target, int down);
/* The joystick from a pointer drag in the Controllers window: dir bits
 * (1 << OSI_JOY_*) held on `port`; 0 when the drag ends. */
void osisession_pointer_joy(osisession *s, int port, unsigned mask);
int  osisession_shift_lock(osisession *s);

/* How the host keyboard drives the C1P's ("key_mode"):
 *   TYPING:     characters: what you type is what the C1P gets (Shift-2 is
 *               ", not the C1P's shifted 2), letters follow the C1P's SHIFT
 *               LOCK, each character a short tap the ROM's scan sees. For
 *               BASIC, the monitor, CONFIG.
 *   POSITIONAL: keys by position on the matrix, held as long as the host key
 *               is (the bindings), for games. */
typedef enum {
    OSI_KEYMODE_TYPING = 0,
    OSI_KEYMODE_POSITIONAL,
    OSI_KEYMODE_COUNT
} osi_keymode;
void osisession_set_key_mode(osisession *s, int mode);
int  osisession_key_mode(osisession *s);

/* Modifier bits a frontend passes with a key. */
#define OSI_MOD_SHIFT 0x01
#define OSI_MOD_CTRL  0x02
#define OSI_MOD_ALT   0x04
#define OSI_MOD_META  0x08

/* A host key. keysym is an X11/xkb keysym (== a GDK keyval; Qt, Win32 and
 * AppKit map through the HID tables below) of the key UNSHIFTED (its
 * position: 'a', not 'A'); unicode is the character it typed (0 for none);
 * repeat is 1 for the host's auto-repeat. Returns 1 if the key drove the
 * machine (consume it), 0 to leave it to the frontend (its menus). System
 * actions are reported through osisession_key_sysaction instead.
 *
 * App shortcuts must not take plain Ctrl+letter: CTRL is a C1P key (Ctrl+C
 * stops BASIC). The family's own (F1 Help in dialogs, F9 Controllers, F12
 * debugger, Ctrl+Shift+H Help) stay with the frontends. */
int  osisession_key_event(osisession *s, uint32_t keysym, uint32_t unicode, int down,
                          unsigned mods, int repeat);
/* The system action a keysym is bound to, or -1. */
int  osisession_key_sysaction(osisession *s, uint32_t keysym);

/* Type text into the C1P (Edit > Paste): queued, one key tap at a time at the
 * pace the ROM's keyboard scan takes (a line end waits a little longer).
 * \n and \r are RETURN. Characters the keyboard cannot make are skipped.
 * Returns the characters queued. */
int  osisession_paste(osisession *s, const char *utf8);
int  osisession_paste_pending(osisession *s);        /* characters left */
void osisession_paste_cancel(osisession *s);

/* Non-printing keys in the keysym space the frontends translate to. */
enum {
    OSI_KEYSYM_NONE = 0,
    OSI_KEYSYM_UP = 0xff52, OSI_KEYSYM_DOWN = 0xff54,
    OSI_KEYSYM_LEFT = 0xff51, OSI_KEYSYM_RIGHT = 0xff53,
    OSI_KEYSYM_ESCAPE = 0xff1b, OSI_KEYSYM_RETURN = 0xff0d,
    OSI_KEYSYM_BACKSPACE = 0xff08, OSI_KEYSYM_TAB = 0xff09,
    OSI_KEYSYM_DELETE = 0xffff, OSI_KEYSYM_PAUSE = 0xff13,
    OSI_KEYSYM_HOME = 0xff50, OSI_KEYSYM_END = 0xff57,
    OSI_KEYSYM_INSERT = 0xff63, OSI_KEYSYM_CAPS_LOCK = 0xffe5,
    OSI_KEYSYM_SPACE = 0x20,
    OSI_KEYSYM_F1 = 0xffbe, OSI_KEYSYM_F2, OSI_KEYSYM_F3, OSI_KEYSYM_F4,
    OSI_KEYSYM_F5, OSI_KEYSYM_F6, OSI_KEYSYM_F7, OSI_KEYSYM_F8,
    OSI_KEYSYM_F9, OSI_KEYSYM_F10, OSI_KEYSYM_F11, OSI_KEYSYM_F12,
    OSI_KEYSYM_LSHIFT = 0xffe1, OSI_KEYSYM_RSHIFT = 0xffe2,
    OSI_KEYSYM_LCTRL = 0xffe3, OSI_KEYSYM_RCTRL = 0xffe4,
    OSI_KEYSYM_LALT = 0xffe9, OSI_KEYSYM_RALT = 0xffea,
    OSI_KEYSYM_KP_0 = 0xffb0, OSI_KEYSYM_KP_1, OSI_KEYSYM_KP_2,
    OSI_KEYSYM_KP_3, OSI_KEYSYM_KP_4, OSI_KEYSYM_KP_5, OSI_KEYSYM_KP_6,
    OSI_KEYSYM_KP_7, OSI_KEYSYM_KP_8, OSI_KEYSYM_KP_9,
    OSI_KEYSYM_KP_ENTER = 0xff8d, OSI_KEYSYM_KP_MULTIPLY = 0xffaa,
    OSI_KEYSYM_KP_DIVIDE = 0xffaf, OSI_KEYSYM_KP_PERIOD = 0xffae
};
/* Native key codes for the platforms whose toolkits do not deliver keysyms:
 * Windows scan code (set 1, with the E0 flag), Linux evdev code (GTK/Qt
 * keycode minus 8) and macOS virtual key code, each mapped to the unshifted
 * keysym of that position. 0 when unknown. */
uint32_t osisession_keysym_from_win_scancode(unsigned scancode, int extended);
uint32_t osisession_keysym_from_evdev(unsigned code);
uint32_t osisession_keysym_from_macos_keycode(unsigned keycode);
/* Name for a keysym ("F1", "Space", "a", "Keypad 5"); returns length. */
int osisession_keysym_name(uint32_t keysym, char *dst, int dstsz);

/* ---- the Controllers window ------------------------------------------------
 * One layout for every toolkit, drawn from the user's photo of a C1P: the
 * keyboard on its putty deck under the CHALLENGER 1P nameplate (53 keys,
 * black with white legends), the SHIFT LOCK lamp, and the two joysticks. In
 * layout units (1.0 = the pitch of one key) from the top-left. `target` is
 * the binding target the part drives, or -1. Static. */
typedef enum {
    OSI_CTL_KEY = 0,          /* a key: label (unshifted), legend (shifted) */
    OSI_CTL_LATCH,            /* SHIFT LOCK: drawn down while latched */
    OSI_CTL_BREAK,            /* BREAK (reset) */
    OSI_CTL_STICK,            /* a joystick's base: drag from its centre */
    OSI_CTL_JOY_DIR,          /* one of a joystick's four arrows */
    OSI_CTL_JOY_FIRE,         /* a joystick's fire button */
    OSI_CTL_PLATE,            /* the nameplate (drawn, not pressed) */
    OSI_CTL_DECK,             /* the keyboard deck (drawn) */
    OSI_CTL_CAPTION           /* text: "Joystick 1" */
} osi_control_kind;

typedef struct {
    int kind;                 /* osi_control_kind */
    const char *label;        /* "Q", "RUB OUT", "SHIFT", "Joystick 1" */
    const char *legend;       /* the shifted legend over it ("!"), or NULL */
    int port;                 /* joystick 0/1, -1 otherwise */
    int target;               /* binding target, or -1 */
    unsigned act_mask;        /* the joystick bits it drives (1 << OSI_JOY_*) */
    float x, y, w, h;
} osi_control;

/* The palette the skin is drawn in (from the photo). */
#define OSI_SKIN_DECK_RGB     0xCDC5BA   /* the putty deck */
#define OSI_SKIN_DECK_DARK    0xBCB8AD   /* its shaded edge */
#define OSI_SKIN_KEY_RGB      0x0E0D12   /* the keys */
#define OSI_SKIN_LEGEND_RGB   0xF4F4F0   /* their legends */
#define OSI_SKIN_PLATE_RGB    0x75859E   /* the aluminium nameplate */
#define OSI_SKIN_PLATE_TEXT   0x0E0D12   /* its lettering */

const osi_control *osisession_controls_layout(int machine, int *n, float *width, float *height);
int osisession_controls_hit(int machine, float x, float y);
/* The direction bits (1 << OSI_JOY_*) for a pointer at (dx, dy) from a
 * stick's centre (+y down) with `radius` its reach: none inside a quarter of
 * it, else one of eight 45-degree sectors. */
unsigned osisession_stick_from_vector(float dx, float dy, float radius);

/* ---- remappable bindings --------------------------------------------------
 * Every target can be driven by one keyboard key (in POSITIONAL mode, and
 * BREAK, the joysticks and the system actions in both) and one gamepad
 * button. Rebinding STEALS. Persisted under "bindings" as the entries that
 * differ from the defaults. */
typedef enum {
    OSI_PAD_BTN_NONE = -1,
    OSI_PAD_BTN_SOUTH = 0, OSI_PAD_BTN_EAST, OSI_PAD_BTN_WEST,
    OSI_PAD_BTN_NORTH, OSI_PAD_BTN_BACK, OSI_PAD_BTN_GUIDE,
    OSI_PAD_BTN_START, OSI_PAD_BTN_LEFT_STICK, OSI_PAD_BTN_RIGHT_STICK,
    OSI_PAD_BTN_LEFT_SHOULDER, OSI_PAD_BTN_RIGHT_SHOULDER,
    OSI_PAD_BTN_DPAD_UP, OSI_PAD_BTN_DPAD_DOWN, OSI_PAD_BTN_DPAD_LEFT,
    OSI_PAD_BTN_DPAD_RIGHT,
    OSI_PAD_BTN_LEFT_TRIGGER, OSI_PAD_BTN_RIGHT_TRIGGER,
    OSI_PAD_BTN_COUNT,
    OSI_PAD_BTN_RAW_BASE = 64, OSI_PAD_BTN_RAW_LAST = 127,
    OSI_PAD_HAT_BASE = 192, OSI_PAD_HAT_LAST = 255
} osi_pad_button;
#define OSI_PAD_HAT_DIRS 8
#define OSI_PAD_BTN_IS_NAMED(b) ((b) >= 0 && (b) < OSI_PAD_BTN_COUNT)
#define OSI_PAD_BTN_IS_RAW(b)   ((b) >= OSI_PAD_BTN_RAW_BASE && (b) <= OSI_PAD_BTN_RAW_LAST)
#define OSI_PAD_BTN_IS_HAT(b)   ((b) >= OSI_PAD_HAT_BASE && (b) <= OSI_PAD_HAT_LAST)

typedef struct {
    uint32_t keysym;          /* 0 = no key */
    int      button;          /* osi_pad_button, NONE = no gamepad button */
} osi_binding;

const char *osi_target_name(int target);         /* "Key: RUB OUT", "Joystick 1: Up" */
const char *osi_target_short_name(int target);   /* "RUB OUT", "Up" */
osi_binding osisession_binding_get(osisession *s, int target);
void osisession_binding_set_key(osisession *s, int target, uint32_t keysym,
                                char *stolen, int stolensz);
void osisession_binding_set_button(osisession *s, int target, int button,
                                   char *stolen, int stolensz);
void osisession_bindings_reset(osisession *s);
const char *osi_pad_button_name(int button);
int osisession_target_for_key(osisession *s, uint32_t keysym);
int osisession_target_for_button(osisession *s, int port, int button);

/* Map mode: after begin(), the next gamepad button pressed on any pad is
 * reported by poll() (returns 1 and the button). cancel() disarms. */
void osisession_gamepad_capture_begin(osisession *s);
void osisession_gamepad_capture_cancel(osisession *s);
int  osisession_gamepad_capture_poll(osisession *s, int *button);

/* ---- gamepads (SDL, hotplugged; started by osisession_start) -------------
 * A pad's d-pad and left stick are its joystick's directions, its buttons
 * what the bindings say (South = fire by default). Pads go to joysticks 1
 * and 2 in connection order unless assigned. */
int  osisession_gamepad_count(osisession *s);
int  osisession_gamepad_name(osisession *s, int idx, char *dst, int dstsz);
void osisession_gamepad_assign(osisession *s, int idx, int port); /* -1 = auto */
int  osisession_gamepad_assignment(osisession *s, int idx);
int  osisession_gamepad_effective_port(osisession *s, int idx);
unsigned osisession_gamepad_generation(osisession *s);
int  osisession_gamepad_last_event(osisession *s, char *dst, int dstsz);

/* ---- cross-thread system actions ------------------------------------------ */
void osisession_sysaction_post(osisession *s, int sysact);
int  osisession_sysaction_take(osisession *s, int *out);

/* ---- the ROMs (built in; Preferences lists them) -------------------------- */
typedef struct {
    const char *name;         /* "SYN600 monitor" */
    const char *file;         /* MAME's name: "monde01.u13" */
    uint32_t size, crc;
    const char *where;        /* "$F800-$FFFF" */
} osi_rom_item;
int osisession_rom_item_count(void);
const osi_rom_item *osisession_rom_item(int i);

/* ---- FujiNet -------------------------------------------------------------*/
int         osisession_parse_hostport(const char *text, char *host, int hostsz, int *port);
int         osisession_fujinet_running(const osisession *s);
int         osisession_fujinet_external(const osisession *s);
const char *osisession_boip_endpoint(const osisession *s);
const char *osisession_fujinet_webui_url(const osisession *s);
int         osisession_fujinet_copy_log(osisession *s, char *dst, int max);
/* The card's link to FujiNet: 1 up, 0 down, -1 no card / not running. */
int         osisession_card_link_up(osisession *s);
/* Status text ("linked", "link down", "no card", "drive A: track 12"). */
int         osisession_card_status(osisession *s, char *dst, int dstsz);

/* ---- media ---------------------------------------------------------------
 * Import a disk image into FujiNet's SD folder so CONFIG can mount it on
 * the card's drives: a .65d (OS-65D's layout: 1-80 tracks of 2304 bytes), a
 * .os5 (osiemu's bit-stream; converted to .65d) or a zip of one. Returns 0
 * and the destination path, or -1 with the error. */
int  osisession_import_disk_to_sd(osisession *s, const char *src_path,
                                  char *dest_out, int dest_sz);
/* Routes a dropped file: a disk image to SD (as above), a cassette file
 * (.bas .lod .txt) to the cassette (Play), anything else to the SD folder. */
int  osisession_import_media(osisession *s, const char *src_path,
                             char *dest_out, int dest_sz);
int  osisession_media_is_disk(const char *path);
int  osisession_media_is_tape(const char *path);

/* ---- the cassette ---------------------------------------------------------
 * The 600's ACIA at $F000 at 300 baud. Play feeds a file's bytes to it (a
 * BASIC listing for LOAD, a monitor .lod for L; line ends become RETURN);
 * Record keeps what SAVE sends until Stop, Save writes it (RETURN as a line
 * end, NULs dropped). */
int  osisession_tape_play(osisession *s, const char *path);
void osisession_tape_record(osisession *s);
void osisession_tape_stop(osisession *s);
int  osisession_tape_save(osisession *s, const char *path);
typedef struct {
    int playing, recording;
    uint32_t pos, len;        /* playing: bytes sent of len */
    uint32_t recorded;        /* bytes recorded */
} osi_tape_state;
void osisession_tape_state(osisession *s, osi_tape_state *out);

const char *osisession_config_path(const osisession *s);
const char *osisession_data_path(const osisession *s);
/* FujiNet's SD folder (Media > Open SD Folder shows it in the file manager). */
const char *osisession_sd_path(const osisession *s);

/* ---- debugger ------------------------------------------------------------*/
osidebug *osisession_debugger(osisession *s);

#ifdef __cplusplus
}
#endif

#endif /* OSISESSION_H */
