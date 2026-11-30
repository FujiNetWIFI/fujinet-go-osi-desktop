/*
 * host.h -- the emulator host: owns the machine and the FujiNet card, runs the
 * machine on its own thread at real speed, and publishes video frames and
 * audio for the session layer.
 *
 * Process-singleton by design, like every core in this family (the card's
 * link is one too). osi_host_start refuses a second concurrent session.
 *
 * Pacing: the machine runs a whole frame at a time against an absolute
 * monotonic deadline ladder at exactly 60 Hz (X1 / 65536). While a frontend
 * feeds display ticks near that rate (osi_host_notify_vsync) the machine
 * phase-locks one frame per tick instead. The boot_smoke test measures it.
 *
 * Typing: the host also plays the keyboard's typed characters and pastes
 * frame by frame (a tap held a few frames, released a few, as the ROM's scan
 * needs), so a paste lands at the speed the C1P takes it.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OSI_HOST_H
#define OSI_HOST_H

#include <stdbool.h>
#include <stdint.h>

#include "osi_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    osi_machine_opts_t m;        /* machine, RAM, speed, BASIC, 630, display;
                                    m.card is the host's own */
    bool card;                   /* the FujiNet card on J1 */
    uint8_t card_saved;          /* its NVRAM: C1P_SET_* as CONTROL left them */
    uint8_t card_prefs;          /* ... and CONFIG's C1P_PREF_* */
    uint8_t card_forced_off;     /* its DIP switches: C1P_SET_* forced off */
    const char *boip_hostport;   /* fujinet-pc's BoIP listener, "host:port" */
    bool card_sync;              /* emulated time waits for the link (tests) */
    bool boot_fujinet;           /* answer the ROM's D/C/W/M? with D */
} osi_host_opts_t;

int  osi_host_start(const osi_host_opts_t *opts);
void osi_host_stop(void);
bool osi_host_is_running(void);
const char *osi_host_last_error(void);

void osi_host_set_paused(bool paused);
bool osi_host_is_paused(void);

/* ---- video: latest-wins single slot of the visible area ---- */
int  osi_host_frame_copy(uint32_t *dst, uint64_t *serial_inout);
void osi_host_frame_size(int *w, int *h);
typedef void (*osi_host_frame_cb)(void *ctx);
void osi_host_set_frame_callback(osi_host_frame_cb cb, void *ctx);
uint64_t osi_host_frame_count(void);
typedef struct {
    uint64_t sleeps, late_ns, resyncs;
    long worst_late_ns;
} osi_host_pacing_t;
void osi_host_pacing(osi_host_pacing_t *out);
double osi_host_frame_rate(void);
void osi_host_notify_vsync(int64_t frame_time_ns);

/* ---- audio: 48 kHz interleaved stereo float ---- */
int  osi_host_audio_copy(float *dst, int max_frames);
void osi_host_audio_reset(void);

/* ---- inputs (any thread; latched by the machine at each frame) ----
 * keys: the matrix the session's sources hold (1 = down), BREAK separately. */
void osi_host_keys_set(const uint8_t matrix[8]);
void osi_host_break_set(bool down);
void osi_host_break_pulse(void);
void osi_host_release_all(void);
/* SHIFT LOCK, the latching key. */
void osi_host_shift_lock_toggle(void);
bool osi_host_shift_lock(void);
/* What the machine's matrix holds now (keys, typing, SHIFT LOCK), for the
 * Controllers window. */
void osi_host_matrix(uint8_t out[8]);

/* A key tap: row, col and the row-0 modifiers held with it (bit 0 SHIFT
 * LOCK, 1 right SHIFT, 2 left SHIFT, 6 CTRL); `gap` frames of release after. */
typedef struct {
    uint8_t row, col, mods, gap;
} osi_tap_t;
/* Queue taps (typing, paste). Returns how many fit. */
int  osi_host_type(const osi_tap_t *taps, int n);
int  osi_host_type_pending(void);
void osi_host_type_cancel(void);

/* ---- the card ---- */
typedef struct {
    bool present, link_up;
    uint8_t enabled, saved, forced_off, prefs;
    uint8_t drive_sel;           /* 0 A, 1 B */
    int track;                   /* the head's track on the selected drive */
} osi_host_card_info_t;
void osi_host_card_info(osi_host_card_info_t *out);
/* The NVRAM changed (CONTROL saved): its new bytes, once. */
bool osi_host_card_take_save(uint8_t *saved, uint8_t *prefs);
/* The DIP switches, while running. */
void osi_host_card_switches(uint8_t forced_off);

/* ---- the cassette ---- */
void osi_host_tape_play(const uint8_t *data, uint32_t len);
void osi_host_tape_record(void);
void osi_host_tape_stop(void);
/* The recording so far, malloc'd (caller frees). */
uint8_t *osi_host_tape_take(uint32_t *len);
void osi_host_tape_state(bool *playing, bool *recording, uint32_t *pos, uint32_t *len,
                         uint32_t *recorded);

/* ---- the screen, as text ---- */
int osi_host_screen_text(char *dst, int dstsz);

/* ---- the run lock ----
 * Held by the machine thread while it runs a frame. Any other thread that
 * reads or edits the machine holds it around the access. Re-entrant per
 * thread; a no-op on the machine thread. Never call osi_host_stop while
 * holding it. */
void osi_host_lock(void);
void osi_host_unlock(void);
void osi_host_park_release(void);
void osi_host_park_reacquire(void);

/* ---- debugger plumbing ---- */
osi_machine_t *osi_host_machine(void);
void osi_host_set_instr_hook(void (*hook)(osi_machine_t *m, void *user), void *user);
void osi_host_set_bus_hook(void (*hook)(osi_machine_t *m, void *user, int kind,
                                        uint16_t addr, uint8_t data),
                           void *user, uint8_t watch);
void osi_host_publish_frame(void);

#ifdef __cplusplus
}
#endif

#endif /* OSI_HOST_H */
