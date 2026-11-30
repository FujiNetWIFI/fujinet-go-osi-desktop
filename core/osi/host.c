/*
 * host.c -- see host.h.
 *
 * The frame slot, the audio ring, the deadline ladder and the vsync phase
 * lock are the siblings' (Channel F's host.c): a latest-wins video slot with a
 * serial, a rate-controlled lock-free audio ring, and a lock that refuses tick
 * sources that are not at the machine's own rate. The machine runs a whole
 * frame at a time.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "host.h"
#include "audioring.h"

#include <pthread.h>
#include <sched.h>
#if defined(__APPLE__)
#include <pthread/qos.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#endif
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- the machine and its thread ---- */

static osi_machine_t s_machine;
static osi_card_t *s_card = NULL;         /* created once, powered per session */
static osi_host_opts_t s_opts;
static char s_boip[128];
static pthread_t s_thread;
static atomic_bool s_running = false;
static atomic_bool s_stop_req = false;
static char s_error[256];
static atomic_bool s_paused;
static long s_frame_ns = 16666667;
static osi_host_pacing_t s_pacing;
static atomic_uint_fast64_t s_frames = 0;
static double s_frame_hz = 0.0;

/* inputs, written by any thread, latched by the machine at each frame */
static pthread_mutex_t s_in_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t s_keys[8];
static atomic_bool s_break;
static atomic_int s_break_pulse;
static atomic_bool s_lock_toggle;         /* SHIFT LOCK pressed: flip at the next frame */
static atomic_bool s_shift_lock;          /* the latch as the machine has it */
static uint8_t s_matrix_seen[8];          /* what the machine saw last frame */

/* the typing queue: taps the machine thread plays frame by frame */
#define TAP_QUEUE 8192
#define TAP_HOLD  3                       /* frames a tap is held down at least */
#define TAP_HOLD_MAX 60                   /* ... and at most, waiting to be read */
#define TAP_READS 2                       /* reads of $DF00 that count as seen */
#define TAP_WAIT_MAX 600                  /* frames a tap waits for the program */
static osi_tap_t s_taps[TAP_QUEUE];
static unsigned s_tap_head, s_tap_tail;   /* under s_in_lock */
static int s_tap_phase;                   /* machine thread: frames left down (>0) or up (<0) */
static osi_tap_t s_tap_now;
static bool s_tap_down;
static int s_tap_held;                   /* frames the tap has been down */
static int s_tap_idle;                   /* frames waited for the program */
static uint32_t s_tap_reads;             /* kbd_reads when the wait or hold began */

/* power-on: answer D/C/W/M? with D */
static bool s_boot_pending;
static uint64_t s_boot_deadline;

/* ---- the run lock -----------------------------------------------------------
 * The machine thread holds it while it runs a frame and lets go between
 * frames (and while the debugger has the machine parked). Every other thread
 * that looks at or edits the machine holds it too (osi_host_lock). */
static pthread_mutex_t s_run_lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_int s_lock_waiters;
static _Thread_local int t_lock_depth;

void osi_host_lock(void)
{
    if (t_lock_depth++ == 0)
    {
        atomic_fetch_add(&s_lock_waiters, 1);
        pthread_mutex_lock(&s_run_lock);
        atomic_fetch_sub(&s_lock_waiters, 1);
    }
}

void osi_host_unlock(void)
{
    if (t_lock_depth > 0 && --t_lock_depth == 0)
        pthread_mutex_unlock(&s_run_lock);
}

void osi_host_park_release(void)
{
    pthread_mutex_unlock(&s_run_lock);
}

void osi_host_park_reacquire(void)
{
    pthread_mutex_lock(&s_run_lock);
}

static void run_lock_take(void)
{
    for (int i = 0; i < 2000 && atomic_load(&s_lock_waiters) > 0; i++)
    {
        if (i < 50)
            sched_yield();
        else
        {
            struct timespec ts = {0, 50000L};
            nanosleep(&ts, NULL);
        }
    }
    pthread_mutex_lock(&s_run_lock);
}

/* ---- frame slot ---- */

static pthread_mutex_t s_frame_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t s_frame[OSI_FB_MAX_W * OSI_FB_MAX_H];
static int s_frame_w = 384, s_frame_h = 192;
static uint64_t s_frame_serial = 0;

static pthread_mutex_t s_cb_lock = PTHREAD_MUTEX_INITIALIZER;
static osi_host_frame_cb s_frame_cb;
static void *s_frame_cb_ctx;

void osi_host_set_frame_callback(osi_host_frame_cb cb, void *ctx)
{
    pthread_mutex_lock(&s_cb_lock);
    s_frame_cb = cb;
    s_frame_cb_ctx = ctx;
    pthread_mutex_unlock(&s_cb_lock);
}

/* A frame identical to the one in the slot is not a new frame: CONFIG and
 * BASIC at a prompt do not move, so without this the frontends would copy,
 * upload and draw the same picture sixty times a second. */
static void frame_publish(const uint32_t *fb)
{
    const size_t bytes = (size_t)s_frame_w * (size_t)s_frame_h * 4;
    pthread_mutex_lock(&s_frame_lock);
    if (s_frame_serial != 0 && memcmp(s_frame, fb, bytes) == 0)
    {
        pthread_mutex_unlock(&s_frame_lock);
        return;
    }
    memcpy(s_frame, fb, bytes);
    s_frame_serial++;
    pthread_mutex_unlock(&s_frame_lock);

    pthread_mutex_lock(&s_cb_lock);
    if (s_frame_cb)
        s_frame_cb(s_frame_cb_ctx);
    pthread_mutex_unlock(&s_cb_lock);
}

int osi_host_frame_copy(uint32_t *dst, uint64_t *serial_inout)
{
    int changed;
    pthread_mutex_lock(&s_frame_lock);
    changed = (*serial_inout != s_frame_serial);
    if (changed)
    {
        memcpy(dst, s_frame, (size_t)s_frame_w * (size_t)s_frame_h * 4);
        *serial_inout = s_frame_serial;
    }
    pthread_mutex_unlock(&s_frame_lock);
    return changed;
}

void osi_host_frame_size(int *w, int *h)
{
    pthread_mutex_lock(&s_frame_lock);
    *w = s_frame_w;
    *h = s_frame_h;
    pthread_mutex_unlock(&s_frame_lock);
}

uint64_t osi_host_frame_count(void)
{
    return atomic_load(&s_frames);
}

double osi_host_frame_rate(void)
{
    return atomic_load(&s_running) ? s_frame_hz : 0.0;
}

void osi_host_publish_frame(void)
{
    static uint32_t fb[OSI_FB_MAX_W * OSI_FB_MAX_H];
    osi_video_lines(&s_machine, s_machine.line_done, OSI_LINES);
    osi_machine_snapshot(&s_machine, fb);
    frame_publish(fb);
}

/* ---- audio ring ---- */

#define RING_TARGET_FRAMES    (OSI_AUDIO_RATE / 30)
#define RING_EMERGENCY_FRAMES (OSI_AUDIO_RATE / 4)

static audioring s_ring;

int osi_host_audio_copy(float *dst, int max_frames)
{
    return audioring_pull(&s_ring, dst, max_frames, RING_TARGET_FRAMES, RING_EMERGENCY_FRAMES);
}

void osi_host_audio_reset(void)
{
    audioring_flush(&s_ring);
}

/* ---- inputs ---- */

void osi_host_keys_set(const uint8_t matrix[8])
{
    pthread_mutex_lock(&s_in_lock);
    memcpy(s_keys, matrix, 8);
    pthread_mutex_unlock(&s_in_lock);
}

void osi_host_break_set(bool down)
{
    atomic_store(&s_break, down);
}

void osi_host_break_pulse(void)
{
    atomic_store(&s_break_pulse, 3);
}

void osi_host_release_all(void)
{
    static const uint8_t none[8];
    osi_host_keys_set(none);
    osi_host_break_set(false);
}

void osi_host_shift_lock_toggle(void)
{
    atomic_store(&s_lock_toggle, true);
}

bool osi_host_shift_lock(void)
{
    return atomic_load(&s_shift_lock);
}

void osi_host_matrix(uint8_t out[8])
{
    pthread_mutex_lock(&s_in_lock);
    memcpy(out, s_matrix_seen, 8);
    pthread_mutex_unlock(&s_in_lock);
}

int osi_host_type(const osi_tap_t *taps, int n)
{
    int queued = 0;
    pthread_mutex_lock(&s_in_lock);
    for (; queued < n; queued++)
    {
        unsigned next = (s_tap_tail + 1) % TAP_QUEUE;
        if (next == s_tap_head)
            break;
        s_taps[s_tap_tail] = taps[queued];
        s_tap_tail = next;
    }
    pthread_mutex_unlock(&s_in_lock);
    return queued;
}

int osi_host_type_pending(void)
{
    pthread_mutex_lock(&s_in_lock);
    int n = (int)((s_tap_tail + TAP_QUEUE - s_tap_head) % TAP_QUEUE) + (s_tap_phase != 0);
    pthread_mutex_unlock(&s_in_lock);
    return n;
}

void osi_host_type_cancel(void)
{
    pthread_mutex_lock(&s_in_lock);
    s_tap_head = s_tap_tail;
    pthread_mutex_unlock(&s_in_lock);
}

/* The machine thread, at the frame boundary: the keys every source holds,
 * the tap being typed, SHIFT LOCK and BREAK, into the machine. */
static void inputs_take(osi_machine_t *m)
{
    if (atomic_exchange(&s_lock_toggle, false))
        m->shift_lock = !m->shift_lock;
    atomic_store(&s_shift_lock, m->shift_lock);

    int pulse = atomic_load(&s_break_pulse);
    m->reset_live = atomic_load(&s_break) || pulse > 0;
    if (pulse > 0)
        atomic_store(&s_break_pulse, pulse - 1);

    pthread_mutex_lock(&s_in_lock);
    memcpy(m->keys_live, s_keys, 8);
    /* The typing queue. A tap starts only once the program reads the keyboard
     * (a busy program -- BASIC testing its memory, running a line -- would
     * miss it, as it misses a finger), is held at least TAP_HOLD frames and
     * until the program has read it, then released for its gap. */
    if (s_tap_phase > 0)
    {
        s_tap_held++;
        bool seen = m->kbd_reads - s_tap_reads >= TAP_READS;
        if (s_tap_held >= TAP_HOLD && (seen || s_tap_held >= TAP_HOLD_MAX))
        {
            s_tap_down = false;
            s_tap_phase = -(int)(s_tap_now.gap ? s_tap_now.gap : TAP_HOLD);
        }
    }
    else if (s_tap_phase < 0)
    {
        if (++s_tap_phase == 0)
        {
            s_tap_reads = m->kbd_reads;
            s_tap_idle = 0;
        }
    }
    if (s_tap_phase == 0 && s_tap_head != s_tap_tail)
    {
        /* wait for the program to look at the keyboard (or give up waiting) */
        if (m->kbd_reads != s_tap_reads || ++s_tap_idle >= TAP_WAIT_MAX)
        {
            s_tap_now = s_taps[s_tap_head];
            s_tap_head = (s_tap_head + 1) % TAP_QUEUE;
            s_tap_down = true;
            s_tap_phase = 1;
            s_tap_held = 0;
            s_tap_reads = m->kbd_reads;
            s_tap_idle = 0;
        }
    }
    if (s_tap_down)
    {
        /* the tap's modifiers replace the held ones, SHIFT LOCK included */
        m->keys_live[0] = (uint8_t)((m->keys_live[0] & ~0x47) | (s_tap_now.mods & 0x46));
        m->keys_live[s_tap_now.row] |= (uint8_t)(1 << s_tap_now.col);
        m->tap_lock = (s_tap_now.mods & 1) ? 1 : 0;
    }
    else
        m->tap_lock = -1;
    pthread_mutex_unlock(&s_in_lock);
}

/* ---- the screen, as text ---- */

static int screen_text_locked(osi_machine_t *m, char *dst, int dstsz)
{
    const bool wide = m->series2 && (m->d800 & OSI_D800_64X16);
    const int cw = wide ? 8 : 16, ch = wide ? 16 : 8, stride = wide ? 64 : 32;
    int x, y, w, h, n = 0;
    osi_machine_area_rect(m->area, wide, &x, &y, &w, &h);
    if (dstsz <= 0)
        return 0;
    for (int row = y / ch; row < (y + h) / ch; row++)
    {
        char line[80];
        int len = 0, last = 0;
        for (int col = x / cw; col < (x + w) / cw && len < 79; col++)
        {
            uint8_t v = m->vram[(row * stride + col) & (OSI_VRAM_SIZE - 1)];
            line[len++] = (v >= 0x20 && v < 0x7F) ? (char)v : (v == 0 ? ' ' : '.');
            if (line[len - 1] != ' ')
                last = len;
        }
        for (int i = 0; i < last && n < dstsz - 2; i++)
            dst[n++] = line[i];
        if (n < dstsz - 1)
            dst[n++] = '\n';
    }
    dst[n] = '\0';
    return n;
}

int osi_host_screen_text(char *dst, int dstsz)
{
    osi_host_lock();
    int n = screen_text_locked(&s_machine, dst, dstsz);
    osi_host_unlock();
    return n;
}

/* ---- the card ---- */

void osi_host_card_info(osi_host_card_info_t *out)
{
    memset(out, 0, sizeof *out);
    osi_host_lock();
    if (atomic_load(&s_running) && s_machine.card)
    {
        const c1p_card_t *c = &s_machine.card->card;
        out->present = true;
        out->link_up = osi_card_link_up(s_machine.card);
        out->enabled = c->settings.enabled;
        out->saved = c->saved;
        out->forced_off = c->forced_off;
        out->prefs = c->settings.prefs;
        out->drive_sel = (c->disk.ora & C1P_PA_SELECT_A) ? 0 : 1;
        out->track = c->disk.cyl[out->drive_sel];
    }
    osi_host_unlock();
}

static pthread_mutex_t s_save_lock = PTHREAD_MUTEX_INITIALIZER;
static bool s_save_due;
static uint8_t s_save_saved, s_save_prefs;

bool osi_host_card_take_save(uint8_t *saved, uint8_t *prefs)
{
    pthread_mutex_lock(&s_save_lock);
    bool due = s_save_due;
    if (due)
    {
        *saved = s_save_saved;
        *prefs = s_save_prefs;
        s_save_due = false;
    }
    pthread_mutex_unlock(&s_save_lock);
    return due;
}

void osi_host_card_switches(uint8_t forced_off)
{
    osi_host_lock();
    if (atomic_load(&s_running) && s_machine.card)
        osi_card_set_switches(s_machine.card, forced_off);
    osi_host_unlock();
}

/* ---- the cassette ---- */

void osi_host_tape_play(const uint8_t *data, uint32_t len)
{
    osi_host_lock();
    osi_acia_play(&s_machine.acia, data, len);
    osi_host_unlock();
}

void osi_host_tape_record(void)
{
    osi_host_lock();
    osi_acia_record(&s_machine.acia);
    osi_host_unlock();
}

void osi_host_tape_stop(void)
{
    osi_host_lock();
    osi_acia_stop(&s_machine.acia);
    osi_host_unlock();
}

uint8_t *osi_host_tape_take(uint32_t *len)
{
    osi_host_lock();
    uint8_t *copy = NULL;
    *len = s_machine.acia.rec_len;
    if (*len)
    {
        copy = malloc(*len);
        if (copy)
            memcpy(copy, s_machine.acia.rec, *len);
        else
            *len = 0;
    }
    osi_host_unlock();
    return copy;
}

void osi_host_tape_state(bool *playing, bool *recording, uint32_t *pos, uint32_t *len,
                         uint32_t *recorded)
{
    osi_host_lock();
    *playing = s_machine.acia.playing;
    *recording = s_machine.acia.recording;
    *pos = s_machine.acia.play_pos;
    *len = s_machine.acia.play_len;
    *recorded = s_machine.acia.rec_len;
    osi_host_unlock();
}

void osi_host_set_paused(bool paused)
{
    atomic_store(&s_paused, paused);
}

bool osi_host_is_paused(void)
{
    return atomic_load(&s_paused);
}

/* ---- debugger plumbing ---- */

osi_machine_t *osi_host_machine(void)
{
    return &s_machine;
}

void osi_host_set_instr_hook(void (*hook)(osi_machine_t *m, void *user), void *user)
{
    osi_host_lock();
    s_machine.instr_hook_user = user;
    s_machine.instr_hook = hook;
    osi_host_unlock();
}

void osi_host_set_bus_hook(void (*hook)(osi_machine_t *m, void *user, int kind,
                                        uint16_t addr, uint8_t data),
                           void *user, uint8_t watch)
{
    osi_host_lock();
    s_machine.bus_hook_user = user;
    s_machine.bus_hook = hook;
    s_machine.watch = hook ? watch : 0;
    osi_host_unlock();
}

/* ---- vsync phase lock ----------------------------------------------------
 * A frontend that presents on the compositor's vsync feeds ticks here. While
 * they keep arriving close to the machine's own rate, the emulator runs one
 * frame per tick and inherits the display's cadence exactly. The lock refuses
 * any source outside +/-8% of the frame period. */

static pthread_mutex_t s_vs_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_vs_cond = PTHREAD_COND_INITIALIZER;
static uint64_t s_vs_count;
static int64_t s_vs_seen_ns;
static int64_t s_vs_period_ns;

#define VS_STALE_NS 250000000LL

static int64_t mono_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

void osi_host_notify_vsync(int64_t frame_time_ns)
{
    int64_t now = mono_ns();
    pthread_mutex_lock(&s_vs_lock);
    if (frame_time_ns != 0)
    {
        int64_t dt = now - s_vs_seen_ns;
        if (s_vs_seen_ns == 0 || dt <= 0 || dt > VS_STALE_NS)
            s_vs_period_ns = 0;
        else if (s_vs_period_ns == 0)
            s_vs_period_ns = dt;
        else
            s_vs_period_ns += (dt - s_vs_period_ns) / 8;
        s_vs_seen_ns = now;
    }
    s_vs_count++;
    pthread_cond_signal(&s_vs_cond);
    pthread_mutex_unlock(&s_vs_lock);
}

static int vsync_usable(long frame_ns)
{
    int ok;
    pthread_mutex_lock(&s_vs_lock);
    ok = s_vs_seen_ns != 0 && (mono_ns() - s_vs_seen_ns) < VS_STALE_NS &&
         s_vs_period_ns > (int64_t)frame_ns * 92 / 100 &&
         s_vs_period_ns < (int64_t)frame_ns * 108 / 100;
    pthread_mutex_unlock(&s_vs_lock);
    return ok;
}

static void add_ns(struct timespec *t, long ns)
{
    t->tv_nsec += ns;
    while (t->tv_nsec >= 1000000000L)
    {
        t->tv_nsec -= 1000000000L;
        t->tv_sec += 1;
    }
}

#if defined(__APPLE__)
static mach_timebase_info_data_t s_tb;

static uint64_t ns_to_mach(uint64_t ns)
{
    if (s_tb.denom == 0)
        mach_timebase_info(&s_tb);
    return ns * s_tb.denom / s_tb.numer;
}

static void apple_realtime_begin(long frame_ns)
{
    thread_time_constraint_policy_data_t p;
    p.period = (uint32_t)ns_to_mach((uint64_t)frame_ns);
    p.computation = (uint32_t)ns_to_mach(5000000ULL);
    p.constraint = (uint32_t)ns_to_mach((uint64_t)frame_ns);
    p.preemptible = 1;
    mach_port_t self = mach_thread_self();
    thread_policy_set(self, THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&p,
                      THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    mach_port_deallocate(mach_task_self(), self);
}
#endif

static long ts_diff_ns(const struct timespec *a, const struct timespec *b)
{
    return (long)((a->tv_sec - b->tv_sec) * 1000000000L + (a->tv_nsec - b->tv_nsec));
}

/* clock_nanosleep(TIMER_ABSTIME) is a no-op under mingw/Wine and Darwin has
 * none: both take a relative sleep. */
static void sleep_until(const struct timespec *next, const struct timespec *now)
{
#if defined(__APPLE__)
    long remain = ts_diff_ns(next, now);
    if (remain <= 0)
        return;
    mach_wait_until(mach_absolute_time() + ns_to_mach((uint64_t)remain));
#elif defined(_WIN32)
    long remain = ts_diff_ns(next, now);
    struct timespec rel;
    if (remain <= 0)
        return;
    rel.tv_sec = remain / 1000000000L;
    rel.tv_nsec = remain % 1000000000L;
    nanosleep(&rel, NULL);
#else
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, next, NULL);
    (void)now;
#endif
}

static int wait_vsync(uint64_t *seen, long timeout_ns)
{
    struct timespec deadline;
    int got = 0;
    clock_gettime(CLOCK_REALTIME, &deadline);
    add_ns(&deadline, timeout_ns);
    pthread_mutex_lock(&s_vs_lock);
    while (s_vs_count == *seen)
        if (pthread_cond_timedwait(&s_vs_cond, &s_vs_lock, &deadline) != 0)
            break;
    if (s_vs_count != *seen)
    {
        *seen = s_vs_count;
        got = 1;
    }
    pthread_mutex_unlock(&s_vs_lock);
    return got;
}

/* ---- the frame ---- */

/* The ROM's prompt is up: answer D. */
static void boot_check(osi_machine_t *m)
{
    if (!s_boot_pending)
        return;
    if (m->frames_done > s_boot_deadline)
    {
        s_boot_pending = false;
        return;
    }
    char text[2048];
    screen_text_locked(m, text, sizeof text);
    if (strstr(text, "D/C/W/M"))
    {
        osi_tap_t d = {3, 6, 0x01, 6};      /* D with SHIFT LOCK down */
        s_boot_pending = false;
        pthread_mutex_lock(&s_in_lock);
        unsigned next = (s_tap_tail + 1) % TAP_QUEUE;
        if (next != s_tap_head)
        {
            s_taps[s_tap_tail] = d;
            s_tap_tail = next;
        }
        pthread_mutex_unlock(&s_in_lock);
    }
}

static void card_save_check(osi_machine_t *m)
{
    uint8_t saved, prefs;
    if (m->card && osi_card_take_save(m->card, &saved, &prefs))
    {
        pthread_mutex_lock(&s_save_lock);
        s_save_saved = saved;
        s_save_prefs = prefs;
        s_save_due = true;
        pthread_mutex_unlock(&s_save_lock);
    }
}

static void *machine_thread(void *arg)
{
    const long frame_ns = s_frame_ns;
    const long vs_timeout_ns = frame_ns * 2;
    struct timespec next, now, frame_start;
    uint64_t vs_seen = 0;
    int locked = 0;
    (void)arg;

#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    apple_realtime_begin(frame_ns);
#endif

    t_lock_depth = 1;
    memset(&s_pacing, 0, sizeof s_pacing);
    pthread_mutex_lock(&s_run_lock);
    clock_gettime(CLOCK_MONOTONIC, &next);

    while (!atomic_load(&s_stop_req))
    {
        if (atomic_load(&s_paused))
        {
            pthread_mutex_unlock(&s_run_lock);
            while (atomic_load(&s_paused) && !atomic_load(&s_stop_req))
            {
                struct timespec nap = {0, 20 * 1000000L};
                nanosleep(&nap, NULL);
            }
            run_lock_take();
            clock_gettime(CLOCK_MONOTONIC, &next);
            continue;
        }
        clock_gettime(CLOCK_MONOTONIC, &frame_start);

        osi_machine_run_frame(&s_machine);
        frame_publish(s_machine.fb);
        audioring_push(&s_ring, s_machine.out, s_machine.out_frames, RING_TARGET_FRAMES);
        s_machine.out_frames = 0;
        atomic_fetch_add(&s_frames, 1);
        inputs_take(&s_machine);
        pthread_mutex_lock(&s_in_lock);
        memcpy(s_matrix_seen, s_machine.keys_live, 8);
        if (s_machine.shift_lock && s_machine.tap_lock < 0)
            s_matrix_seen[0] |= 0x01;
        pthread_mutex_unlock(&s_in_lock);
        boot_check(&s_machine);
        card_save_check(&s_machine);

        pthread_mutex_unlock(&s_run_lock);

        if (vsync_usable(frame_ns) && wait_vsync(&vs_seen, vs_timeout_ns))
        {
            clock_gettime(CLOCK_MONOTONIC, &now);
            if (ts_diff_ns(&now, &frame_start) >= frame_ns / 2)
            {
                locked = 1;
                next = now;
                run_lock_take();
                continue;
            }
            next = frame_start;
        }
        else if (locked)
        {
            locked = 0;
            clock_gettime(CLOCK_MONOTONIC, &next);
        }

        add_ns(&next, frame_ns);
        clock_gettime(CLOCK_MONOTONIC, &now);
        {
            long behind = ts_diff_ns(&now, &next);
            if (behind > 4 * frame_ns)
            {
                next = now;
                s_pacing.resyncs++;
            }
            else if (behind < 0)
            {
                struct timespec woke;
                long late;
                sleep_until(&next, &now);
                clock_gettime(CLOCK_MONOTONIC, &woke);
                late = ts_diff_ns(&woke, &next);
                s_pacing.sleeps++;
                if (late > 0)
                {
                    s_pacing.late_ns += (uint64_t)late;
                    if (late > s_pacing.worst_late_ns)
                        s_pacing.worst_late_ns = late;
                }
            }
        }
        run_lock_take();
    }
    pthread_mutex_unlock(&s_run_lock);
    return NULL;
}

/* ---- lifecycle ---- */

const char *osi_host_last_error(void)
{
    return s_error;
}

bool osi_host_is_running(void)
{
    return atomic_load(&s_running);
}

int osi_host_start(const osi_host_opts_t *opts)
{
    if (atomic_load(&s_running))
    {
        snprintf(s_error, sizeof s_error, "a session is already running");
        return -1;
    }
    s_error[0] = '\0';
    if (!opts || opts->m.machine < 0 || opts->m.machine >= OSI_MACHINE_COUNT)
    {
        snprintf(s_error, sizeof s_error, "unknown machine");
        return -1;
    }
    s_opts = *opts;
    snprintf(s_boip, sizeof s_boip, "%s", opts->boip_hostport ? opts->boip_hostport : "");
    s_opts.boip_hostport = s_boip;

    osi_machine_opts_t mo = opts->m;
    mo.card = NULL;
    if (opts->card)
    {
        if (!s_card)
            s_card = osi_card_create();
        if (!s_card)
        {
            snprintf(s_error, sizeof s_error, "cannot create the FujiNet card");
            return -1;
        }
        /* the card powers on with the C1P, before the CPU's first vector fetch */
        if (osi_card_power_on(s_card, s_boip, opts->card_sync, opts->card_saved,
                              opts->card_prefs, opts->card_forced_off, 0) != 0)
        {
            snprintf(s_error, sizeof s_error, "the FujiNet address \"%s\" does not parse", s_boip);
            return -1;
        }
        mo.card = s_card;
    }

    osi_machine_track(&s_machine, false);
    osi_machine_init(&s_machine, &mo);
    pthread_mutex_lock(&s_frame_lock);
    s_frame_w = s_machine.fb_w;
    s_frame_h = s_machine.fb_h;
    s_frame_serial = 0;
    pthread_mutex_unlock(&s_frame_lock);

    s_frame_hz = OSI_FRAME_HZ;
    s_frame_ns = (long)(1e9 / s_frame_hz + 0.5);

    atomic_store(&s_break_pulse, 0);
    atomic_store(&s_break, false);
    atomic_store(&s_lock_toggle, false);
    atomic_store(&s_paused, false);
    pthread_mutex_lock(&s_in_lock);
    memset(s_keys, 0, sizeof s_keys);
    s_tap_head = s_tap_tail = 0;
    s_tap_phase = 0;
    s_tap_down = false;
    pthread_mutex_unlock(&s_in_lock);
    s_boot_pending = opts->boot_fujinet;
    s_boot_deadline = 600;                    /* ten seconds to see the prompt */
    inputs_take(&s_machine);
    audioring_producer_reset(&s_ring);
    atomic_store(&s_frames, 0);

    atomic_store(&s_stop_req, false);
    if (pthread_create(&s_thread, NULL, machine_thread, NULL) != 0)
    {
        snprintf(s_error, sizeof s_error, "cannot start the machine thread");
        osi_card_power_off(s_card);
        return -1;
    }
    atomic_store(&s_running, true);
    return 0;
}

void osi_host_pacing(osi_host_pacing_t *out)
{
    *out = s_pacing;
}

void osi_host_stop(void)
{
    if (!atomic_load(&s_running))
        return;
    atomic_store(&s_stop_req, true);
    osi_host_notify_vsync(0);
    pthread_join(s_thread, NULL);
    atomic_store(&s_running, false);
    osi_card_power_off(s_card);
    osi_acia_stop(&s_machine.acia);
    pthread_mutex_lock(&s_frame_lock);
    s_frame_serial = 0;
    pthread_mutex_unlock(&s_frame_lock);
}
