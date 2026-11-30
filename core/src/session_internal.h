/*
 * osisession's private state. Not installed; only the core/src sources
 * include it. One struct shared by the session's C modules (settings,
 * paths, media, roms, audio, gamepads, bindings).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OSI_SESSION_INTERNAL_H
#define OSI_SESSION_INTERNAL_H

#include <pthread.h>
#include <stdint.h>

#include "osisession.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OSI_PATH_MAX 1024

typedef struct setting_kv {
    char *key;
    char *val;
    struct setting_kv *next;
} setting_kv;

struct osisession {
    char config_dir[OSI_PATH_MAX];
    char data_dir[OSI_PATH_MAX];
    char settings_file[OSI_PATH_MAX];

    setting_kv *settings;
    pthread_mutex_t settings_mtx;
    int settings_dirty;

    char last_error[256];

    /* ---- FujiNet runtime (fujinet_runtime.c) ---- */
    char fujinet_root[OSI_PATH_MAX];    /* <data>/fujinet */
    char fujinet_config[OSI_PATH_MAX];  /* .../fnconfig.ini */
    char fujinet_sd[OSI_PATH_MAX];      /* .../SD */
    char fujinet_data[OSI_PATH_MAX];    /* .../data */
    char fujinet_lib[OSI_PATH_MAX];     /* resolved libfujinet path, "" until then */
    int  fujinet_disabled;              /* the caller passed fujinet_lib "" */
    char fujinet_runtime_src[OSI_PATH_MAX]; /* caller-given pristine tree, or "" */
    char webui_url[64];                 /* http://127.0.0.1:11527/ */
    int  fujinet_running;
    int  fujinet_external;              /* dialing a FujiNet that isn't ours */
    char boip_endpoint[80];             /* "host:port" the cartridge dials */
    char boip_addr[80];                 /* the external address as typed */

    /* cross-thread system-action latch (see osisession_sysaction_post) */
    pthread_mutex_t sysact_mtx;
    unsigned sysact_pending;

    /* the running configuration */
    osisession_start_opts opts;
    int run_machine;                   /* osi_machine the host was started with */
    /* keys the keyboard currently holds, by target, so a release clears
     * exactly what its press asserted even if the binding changed meanwhile */
    uint32_t held_keysym[OSI_TARGET_COUNT];
    int key_mode;                      /* osi_keymode */

    /* What holds each target down, one bit per source (SRC_*), so that
     * letting go of one source never releases another's. input_mtx covers
     * these and the calls that hand the result to the host. */
    pthread_mutex_t input_mtx;
    uint32_t src[OSI_TARGET_COUNT];
    unsigned pointer_joy[OSI_PLAYERS];

    void *audio;              /* audio_sdl.c state, NULL until started */
    void *gamepad;            /* gamepad_sdl.c state, NULL until started */
    void *debugger;           /* osidebug, lazily created */
    int running;

    /* the last gamepad hot-plug event, for a frontend toast */
    pthread_mutex_t pad_event_mtx;
    char pad_event[128];
};

void settings_init(struct osisession *s);
void settings_free_all(struct osisession *s);

int paths_init(struct osisession *s, const char *config_dir,
               const char *data_dir);
/* The in-process FujiNet makes its runtime root the process's working
 * directory (its PC firmware opens data/ relative to it), so a path a user
 * gave relative to where they started the app -- a command-line argument --
 * is resolved against the directory the first session was created in.
 * paths_resolve returns `path` itself when it is absolute, else `buf`. */
void paths_capture_launch_dir(void);
const char *paths_resolve(const char *path, char *buf, size_t bufsz);
/* Locate libfujinet and provision the runtime tree (fnconfig.ini + data/ +
 * SD/) into <data>/fujinet on first run. Returns 0, or -1 if no runtime is
 * available (not fatal to the session -- see fujinet_start). */
int paths_provision_fujinet(struct osisession *s);

void session_set_error(struct osisession *s, const char *fmt, ...);
/* A file's bytes, or the one entry of a zip of one with an extension from
 * `exts` (".65d .os5"): malloc'd (caller frees), NULL with why. */
uint8_t *session_read_file(const char *path, const char *const *exts, uint32_t max,
                           uint32_t *len, char *entry_name, int namesz, char *why, int whysz);

/* fujinet_runtime.c */
int  fujinet_start(struct osisession *s);
void fujinet_stop(struct osisession *s);
/* Block (up to timeout_ms) until the BoIP port accepts, so the cartridge's
 * first dial-out finds the listener. Returns 0 once up, -1 on timeout. */
int  fujinet_wait_for_boip(struct osisession *s, int timeout_ms);

/* Who is holding an input down (the bits of src[]): the keyboard, the
 * Controllers window's pointer, and for each gamepad (by the stable
 * owner number its slot was given, 0 to OSI_MAX_PADS - 1) its buttons and its
 * analog sticks / hat separately. So letting go of one never releases
 * another, even two pads or two buttons bound to the one key. */
#define OSI_MAX_PADS  8
#define SRC_KEYBOARD 1u
#define SRC_PAD(owner)   (1u << (1 + (owner)))
#define SRC_STICK(owner) (1u << (1 + OSI_MAX_PADS + (owner)))
#define SRC_POINTER  (1u << (1 + 2 * OSI_MAX_PADS))
#define SRC_PULSE    (1u << (2 + 2 * OSI_MAX_PADS))

/* paths.c: mkdir -p. */
int paths_mkdir_p(const char *path);

/* input.c: the keys, the joysticks and BREAK, from every source; typing. */
void input_init(struct osisession *s);
/* Let go of every source and tell the host (a start). */
void input_clear(struct osisession *s);
/* A power cycle replaced the machine: hand it what is still held. */
void input_after_power_cycle(struct osisession *s);
void input_stop(struct osisession *s);
/* One source's hold on a target (the bits of src[]). */
void input_set(struct osisession *s, int target, uint32_t source, int down);

/* audio_sdl.c */
int  audio_start(struct osisession *s);
void audio_stop(struct osisession *s);

/* gamepad_sdl.c */
int  gamepad_start(struct osisession *s);
void gamepad_stop(struct osisession *s);
/* Called by the gamepad thread for the pad that owns `owner`. press: a pad
 * button drives a target (a joystick contact, a key, BREAK) -- the pad's
 * SRC_PAD source. stick: an analog stick or hat drives a joystick direction
 * (osi_joy) -- its SRC_STICK source. */
void session_gamepad_press(struct osisession *s, int owner, int target, int down);
void session_gamepad_stick(struct osisession *s, int owner, int port, int act, int down);
/* Called by the gamepad thread on a connect/disconnect. */
void session_gamepad_event(struct osisession *s, const char *text);

/* debug.c: the session tells the debugger when the machine goes away and
 * comes back (a power cycle replaces it), and starts the FujiNet trace
 * before the first. */
void osidebug_trace_fujinet(struct osisession *s);
void osidebug_before_power_cycle(struct osisession *s);
void osidebug_after_power_cycle(struct osisession *s);
void osidebug_destroy(struct osisession *s);

#ifdef __cplusplus
}
#endif

#endif /* OSI_SESSION_INTERNAL_H */
