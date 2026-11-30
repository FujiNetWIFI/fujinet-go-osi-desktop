/*
 * session.c -- the frontend contract (core/include/osisession.h) over the
 * Challenger 1P host (core/osi/host.h): a C1P with its built-in ROMs and the
 * FujiNet card on J1.
 *
 * The C modules beside it (settings, paths, media, roms, input, controls,
 * audio, gamepads, bindings) share the session struct through
 * session_internal.h; this file owns the lifecycle, the power cycles, the
 * card's NVRAM and status, and FujiNet's address. Ported from the Channel F
 * sibling's session.c.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "session_internal.h"
#include "bindings.h"
#include "osidebug.h"
#include "host.h"

/* ---- names ---------------------------------------------------------------- */

const char *osi_machine_name(int machine)
{
    switch (machine)
    {
    case OSI_MACHINE_C1P_SERIES2: return "Challenger 1P (Series II)";
    case OSI_MACHINE_C1P_SERIES1: return "Challenger 1P (Series I) / Superboard II";
    default: return "";
    }
}

const char *osi_area_name(int area)
{
    switch (area)
    {
    case OSI_AREA_TV: return "TV (24 x 24, 48 x 12)";
    case OSI_AREA_SB3: return "Superboard III (32 x 28)";
    case OSI_AREA_FULL: return "Whole screen memory";
    default: return "";
    }
}

const char *osi_phosphor_name(int phosphor)
{
    switch (phosphor)
    {
    case OSI_PHOSPHOR_WHITE: return "White";
    case OSI_PHOSPHOR_GREEN: return "Green";
    case OSI_PHOSPHOR_AMBER: return "Amber";
    default: return "";
    }
}

static int clamp(int v, int lo, int hi, int def)
{
    return v < lo || v > hi ? def : v;
}

/* The shape on a 4:3 TV that shows 52.6 us of a 63.5 us line and 240 of its
 * lines: the 600 scans 512 dots in 65.1 us (X1 / 256 a line), so a dot is
 * 0.127 us wide; a line is a line. */
void osisession_display_aspect(int area, int square_pixels, int *num, int *den)
{
    int x, y, w, h;
    extern void osi_machine_area_rect(int area, bool wide, int *x, int *y, int *w, int *h);
    osi_machine_area_rect(clamp(area, 0, OSI_AREA_COUNT - 1, OSI_AREA_TV), false, &x, &y, &w, &h);
    if (square_pixels)
    {
        *num = w;
        *den = h * 2;       /* a 32-column dot is two raster dots, a line one */
        return;
    }
    const double dot_us = 256.0 / 512.0 / (3932160.0 / 1e6);
    const double fw = w * dot_us / 52.6, fh = h / 240.0;
    *num = (int)(fw * 4.0 * 1000.0 + 0.5);
    *den = (int)(fh * 3.0 * 1000.0 + 0.5);
}

/* ---- errors and gamepad events ------------------------------------------- */

void session_set_error(struct osisession *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s->last_error, sizeof s->last_error, fmt, ap);
    va_end(ap);
}

void session_gamepad_event(struct osisession *s, const char *text)
{
    pthread_mutex_lock(&s->pad_event_mtx);
    snprintf(s->pad_event, sizeof s->pad_event, "%s", text);
    pthread_mutex_unlock(&s->pad_event_mtx);
}

int osisession_gamepad_last_event(osisession *s, char *dst, int dstsz)
{
    int n;
    if (!dst || dstsz <= 0)
        return 0;
    pthread_mutex_lock(&s->pad_event_mtx);
    n = snprintf(dst, (size_t)dstsz, "%s", s->pad_event);
    pthread_mutex_unlock(&s->pad_event_mtx);
    return n;
}

/* ---- lifecycle ------------------------------------------------------------- */

osisession *osisession_new(const osisession_paths *paths)
{
    struct osisession *s;

    paths_capture_launch_dir();
    s = calloc(1, sizeof *s);
    if (!s)
        return NULL;

    pthread_mutex_init(&s->settings_mtx, NULL);
    pthread_mutex_init(&s->sysact_mtx, NULL);
    pthread_mutex_init(&s->pad_event_mtx, NULL);
    pthread_mutex_init(&s->input_mtx, NULL);
    input_init(s);

    if (paths_init(s, paths ? paths->config_dir : NULL, paths ? paths->data_dir : NULL) != 0)
    {
        osisession_free(s);
        return NULL;
    }
    settings_init(s);
    bindings_init(s);
    s->key_mode = clamp(osisession_get_int(s, "key_mode", OSI_KEYMODE_TYPING), 0,
                        OSI_KEYMODE_COUNT - 1, OSI_KEYMODE_TYPING);

    if (paths && paths->fujinet_lib)
    {
        snprintf(s->fujinet_lib, sizeof s->fujinet_lib, "%s", paths->fujinet_lib);
        s->fujinet_disabled = !paths->fujinet_lib[0];
    }
    if (paths && paths->fujinet_runtime_src)
        snprintf(s->fujinet_runtime_src, sizeof s->fujinet_runtime_src, "%s",
                 paths->fujinet_runtime_src);
    return s;
}

void osisession_free(osisession *s)
{
    if (!s)
        return;
    osisession_stop(s);
    osisession_settings_flush(s);
    settings_free_all(s);
    osidebug_destroy(s);
    pthread_mutex_destroy(&s->settings_mtx);
    pthread_mutex_destroy(&s->sysact_mtx);
    pthread_mutex_destroy(&s->pad_event_mtx);
    pthread_mutex_destroy(&s->input_mtx);
    free(s);
}

void osisession_default_opts(osisession *s, osisession_start_opts *o)
{
    memset(o, 0, sizeof *o);
    o->machine = clamp(osisession_get_int(s, "machine", OSI_MACHINE_C1P_SERIES2), 0,
                       OSI_MACHINE_COUNT - 1, OSI_MACHINE_C1P_SERIES2);
    o->ram_kb = osisession_get_int(s, "ram_kb", 8) == 4 ? 4 : 8;
    o->cpu_fast = osisession_get_int(s, "cpu_fast", 0) != 0;
    o->basic_fixed = osisession_get_int(s, "basic_fixed", 0) != 0;
    o->has630 = osisession_get_int(s, "has630", 1) != 0;
    o->series1_dac = osisession_get_int(s, "series1_dac", 0) != 0;
    o->area = clamp(osisession_get_int(s, "display_area", OSI_AREA_TV), 0, OSI_AREA_COUNT - 1,
                    OSI_AREA_TV);
    o->phosphor = clamp(osisession_get_int(s, "phosphor", OSI_PHOSPHOR_WHITE), 0,
                        OSI_PHOSPHOR_COUNT - 1, OSI_PHOSPHOR_WHITE);
    o->card = osisession_get_int(s, "card", 1) != 0;
    o->card_ram = osisession_get_int(s, "card_ram", 1) != 0;
    o->card_floppy = osisession_get_int(s, "card_floppy", 1) != 0;
    o->boot_fujinet = osisession_get_int(s, "boot_fujinet", 1) != 0;
    o->enable_fujinet = osisession_get_int(s, "enable_fujinet", 1);
    o->external_fujinet = osisession_get_int(s, "fujinet_external", 0);
    o->boip_connect = osisession_get_str(s, "fujinet_external_addr", NULL);
    o->enable_audio = osisession_get_int(s, "enable_audio", 1);
    o->enable_gamepad = osisession_get_int(s, "enable_gamepad", 1);
}

static int host_up(struct osisession *s)
{
    osi_host_opts_t ho;
    memset(&ho, 0, sizeof ho);
    ho.m.machine = s->opts.machine;
    ho.m.ram_kb = s->opts.ram_kb;
    ho.m.cpu_fast = s->opts.cpu_fast;
    ho.m.basic_fixed = s->opts.basic_fixed;
    ho.m.has630 = s->opts.has630;
    ho.m.series1_dac = s->opts.series1_dac;
    ho.m.area = s->opts.area;
    ho.m.phosphor = s->opts.phosphor;
    ho.m.shift_lock = osisession_get_int(s, "shift_lock", 1) != 0;
    ho.card = s->opts.card;
    /* the card's NVRAM: what CONFIG last saved (RAM and floppy on, no prefs) */
    ho.card_saved = (uint8_t)(osisession_get_int(s, "card_saved", C1P_SET_ALL) & C1P_SET_ALL);
    ho.card_prefs = (uint8_t)(osisession_get_int(s, "card_prefs", 0) & C1P_PREF_ALL);
    ho.card_forced_off = (uint8_t)((s->opts.card_ram ? 0 : C1P_SET_RAM) |
                                   (s->opts.card_floppy ? 0 : C1P_SET_FLOPPY));
    /* A session whose FujiNet is disabled outright (fujinet_lib "", the
     * tests) dials nothing, so it never picks up someone else's FujiNet. */
    if (s->fujinet_disabled && !s->fujinet_external)
        s->boip_endpoint[0] = '\0';
    ho.boip_hostport = s->boip_endpoint[0] ? s->boip_endpoint : "127.0.0.1:1";
    ho.card_sync = getenv("OSI_CARD_SYNC") != NULL;
    /* D boots drive A: only worth answering when a FujiNet can fill it. With
     * no disk the ROM's boot waits for an index forever, as on the hardware. */
    ho.boot_fujinet = s->opts.card && s->opts.card_floppy && s->opts.boot_fujinet &&
                      (s->fujinet_external || (s->opts.enable_fujinet && !s->fujinet_disabled));

    if (osi_host_start(&ho) != 0)
    {
        session_set_error(s, "%s", osi_host_last_error());
        return -1;
    }
    s->run_machine = s->opts.machine;
    input_after_power_cycle(s);
    return 0;
}

static int power_cycle(struct osisession *s)
{
    int rc;
    osidebug_before_power_cycle(s);
    osi_host_stop();
    osi_host_lock();
    rc = host_up(s);
    osidebug_after_power_cycle(s);
    osi_host_unlock();
    return rc;
}

static void adopt_opts(struct osisession *s, const osisession_start_opts *opts)
{
    s->opts = *opts;
    s->opts.machine = clamp(opts->machine, 0, OSI_MACHINE_COUNT - 1, OSI_MACHINE_C1P_SERIES2);
    s->opts.area = clamp(opts->area, 0, OSI_AREA_COUNT - 1, OSI_AREA_TV);
    s->opts.ram_kb = opts->ram_kb == 4 ? 4 : 8;
    snprintf(s->boip_addr, sizeof s->boip_addr, "%s", opts->boip_connect ? opts->boip_connect : "");
    s->opts.boip_connect = s->boip_addr;
}

int osisession_start(osisession *s, const osisession_start_opts *opts)
{
    osisession_start_opts local;

    if (s->running)
        return 0;
    s->last_error[0] = '\0';
    if (!opts)
    {
        osisession_default_opts(s, &local);
        opts = &local;
    }
    adopt_opts(s, opts);
    input_clear(s);
    osidebug_trace_fujinet(s);

    s->fujinet_external = 0;
    snprintf(s->boip_endpoint, sizeof s->boip_endpoint, "127.0.0.1:%d", OSISESSION_BOIP_PORT);
    if (s->opts.external_fujinet)
    {
        char host[64];
        int port;
        if (osisession_parse_hostport(s->opts.boip_connect, host, sizeof host, &port) != 0)
        {
            session_set_error(s,
                              "\"%s\" is not an address:port for the external FujiNet "
                              "(example: 127.0.0.1:%d)",
                              s->opts.boip_connect ? s->opts.boip_connect : "",
                              OSISESSION_BOIP_PORT);
            return -1;
        }
        s->fujinet_external = 1;
        snprintf(s->boip_endpoint, sizeof s->boip_endpoint, "%s:%d", host, port);
    }

    /* FujiNet FIRST: it listens and the card dials in. Failing to start is
     * not fatal (the card redials once a second). An external FujiNet is
     * someone else's to start. */
    if (s->opts.enable_fujinet && !s->fujinet_disabled && !s->fujinet_external)
    {
        if (fujinet_start(s) == 0)
            fujinet_wait_for_boip(s, 3000);
    }
    else if (!s->opts.enable_fujinet && !s->fujinet_external)
        s->boip_endpoint[0] = '\0';

    osi_host_lock();
    if (host_up(s) != 0)
    {
        osi_host_unlock();
        fujinet_stop(s);
        return -1;
    }
    s->running = 1;
    osidebug_after_power_cycle(s);
    osi_host_unlock();

    if (s->opts.enable_gamepad && gamepad_start(s) != 0)
    {
        fprintf(stderr, "osi: gamepads unavailable (%s)\n", s->last_error);
        s->last_error[0] = '\0';
    }
    if (s->opts.enable_audio && audio_start(s) != 0)
    {
        fprintf(stderr, "osi: audio unavailable (%s); continuing silent\n", s->last_error);
        s->last_error[0] = '\0';
    }
    return 0;
}

static void card_nvram_poll(struct osisession *s);

void osisession_stop(osisession *s)
{
    if (!s->running)
        return;
    card_nvram_poll(s);
    osisession_set_int(s, "shift_lock", osi_host_shift_lock() ? 1 : 0);
    audio_stop(s);
    gamepad_stop(s);
    input_stop(s);
    osidebug_before_power_cycle(s);
    osi_host_stop();
    fujinet_stop(s);
    s->fujinet_external = 0;
    s->running = 0;
}

int osisession_is_running(const osisession *s)
{
    return s->running;
}

const char *osisession_last_error(const osisession *s)
{
    return s->last_error;
}

int osisession_restart(osisession *s)
{
    osisession_start_opts opts;

    if (s->running)
    {
        card_nvram_poll(s);
        osisession_set_int(s, "shift_lock", osi_host_shift_lock() ? 1 : 0);
    }
    osisession_settings_flush(s);
    osisession_default_opts(s, &opts);
    if (!s->running)
        return osisession_start(s, &opts);

    /* FujiNet or the device toggles change what runs beside the machine: a
     * full restart. Anything else is a machine option: a power cycle. */
    if (!!opts.enable_fujinet != !!s->opts.enable_fujinet ||
        !!opts.external_fujinet != !!s->opts.external_fujinet ||
        strcmp(opts.boip_connect ? opts.boip_connect : "", s->boip_addr) ||
        !!opts.enable_audio != !!s->opts.enable_audio ||
        !!opts.enable_gamepad != !!s->opts.enable_gamepad)
    {
        osisession_stop(s);
        return osisession_start(s, &opts);
    }
    adopt_opts(s, &opts);
    return power_cycle(s);
}

void osisession_break(osisession *s)
{
    if (s->running)
        osi_host_break_pulse();
}

void osisession_set_paused(osisession *s, int paused)
{
    if (s->running)
        osi_host_set_paused(paused != 0);
}

int osisession_is_paused(const osisession *s)
{
    return s->running && osi_host_is_paused();
}

/* ---- the card's NVRAM ------------------------------------------------------ */

/* CONFIG saves its layout and the card's modules through CONTROL; the card
 * keeps them in flash, here in the settings store. */
static void card_nvram_poll(struct osisession *s)
{
    uint8_t saved, prefs;
    if (s->running && osi_host_card_take_save(&saved, &prefs))
    {
        osisession_set_int(s, "card_saved", saved);
        osisession_set_int(s, "card_prefs", prefs);
    }
}

/* ---- video ------------------------------------------------------------------ */

int osisession_copy_frame(osisession *s, uint32_t *dst, uint64_t *serial_inout)
{
    if (!s->running)
        return 0;
    card_nvram_poll(s);
    return osi_host_frame_copy(dst, serial_inout);
}

void osisession_frame_size(osisession *s, int *w, int *h)
{
    if (s->running)
        osi_host_frame_size(w, h);
    else
    {
        int x, y;
        extern void osi_machine_area_rect(int area, bool wide, int *x, int *y, int *w, int *h);
        osi_machine_area_rect(clamp(osisession_get_int(s, "display_area", OSI_AREA_TV), 0,
                                    OSI_AREA_COUNT - 1, OSI_AREA_TV),
                              false, &x, &y, w, h);
    }
}

void osisession_set_frame_callback(osisession *s, osisession_frame_cb cb, void *ctx)
{
    (void)s;
    osi_host_set_frame_callback(cb, ctx);
}

uint64_t osisession_frame_count(osisession *s)
{
    return s->running ? osi_host_frame_count() : 0;
}

int osisession_refresh_rate(osisession *s)
{
    (void)s;
    return 60;
}

void osisession_notify_vsync(osisession *s, int64_t frame_time_ns)
{
    if (s->running)
        osi_host_notify_vsync(frame_time_ns);
}

int osisession_screen_text(osisession *s, char *dst, int dstsz)
{
    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    return s->running ? osi_host_screen_text(dst, dstsz) : 0;
}

/* ---- audio ------------------------------------------------------------------ */

int osisession_render_audio(osisession *s, float *out, int nframes)
{
    int got = 0;
    if (nframes <= 0)
        return 0;
    if (s->running)
        got = osi_host_audio_copy(out, nframes);
    if (got < nframes)
        memset(out + 2 * got, 0, sizeof(float) * 2 * (size_t)(nframes - got));
    const float gain = (float)osisession_get_int(s, "volume", 100) / 100.0f;
    if (gain < 0.999f)
        for (int i = 0; i < 2 * got; i++)
            out[i] *= gain;
    return nframes;
}

void osisession_set_volume(osisession *s, int percent)
{
    if (percent < 0)
        percent = 0;
    if (percent > 100)
        percent = 100;
    osisession_set_int(s, "volume", percent);
}

/* ---- FujiNet --------------------------------------------------------------- */

int osisession_fujinet_running(const osisession *s)
{
    return s->fujinet_running;
}

const char *osisession_fujinet_webui_url(const osisession *s)
{
    return s->fujinet_external ? "" : s->webui_url;
}

int osisession_parse_hostport(const char *text, char *host, int hostsz, int *port)
{
    char buf[80], *colon, *end;
    const char *name = "127.0.0.1";
    long num = OSISESSION_BOIP_PORT;
    size_t len, i;

    if (!text)
        text = "";
    while (*text == ' ' || *text == '\t')
        text++;
    len = strlen(text);
    while (len && (text[len - 1] == ' ' || text[len - 1] == '\t' || text[len - 1] == '\n' ||
                   text[len - 1] == '\r'))
        len--;
    if (len >= sizeof buf)
        return -1;
    memcpy(buf, text, len);
    buf[len] = '\0';

    if (len)
    {
        colon = strrchr(buf, ':');
        if (colon)
        {
            *colon = '\0';
            name = buf;
            if (!*name)
                return -1;
            text = colon + 1;
        }
        else
            text = buf;
        if (!*text)
            return -1;
        num = strtol(text, &end, 10);
        if (*end || num < 1 || num > 65535)
            return -1;
        if (colon)
        {
            int digits_only = 1, octet[4], used = 0, k;
            for (i = 0; name[i]; i++)
            {
                char ch = name[i];
                int alnum = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') ||
                            (ch >= 'A' && ch <= 'Z');
                if (!alnum && ch != '-' && ch != '_' && ch != '.')
                    return -1;
                if (!(ch >= '0' && ch <= '9') && ch != '.')
                    digits_only = 0;
            }
            if (name[0] == '.' || name[i - 1] == '.' || strstr(name, ".."))
                return -1;
            if (digits_only)
            {
                if (sscanf(name, "%d.%d.%d.%d%n", &octet[0], &octet[1], &octet[2], &octet[3],
                           &used) != 4 ||
                    name[used])
                    return -1;
                for (k = 0; k < 4; k++)
                    if (octet[k] < 0 || octet[k] > 255)
                        return -1;
            }
        }
    }
    if ((int)strlen(name) >= hostsz)
        return -1;
    memcpy(host, name, strlen(name) + 1);
    *port = (int)num;
    return 0;
}

int osisession_fujinet_external(const osisession *s)
{
    return s->fujinet_external;
}

const char *osisession_boip_endpoint(const osisession *s)
{
    return s->boip_endpoint[0] ? s->boip_endpoint : "127.0.0.1:11528";
}

int osisession_card_link_up(osisession *s)
{
    osi_host_card_info_t ci;
    if (!s->running)
        return -1;
    osi_host_card_info(&ci);
    if (!ci.present)
        return -1;
    return ci.link_up ? 1 : 0;
}

int osisession_card_status(osisession *s, char *dst, int dstsz)
{
    osi_host_card_info_t ci;
    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    if (!s->running)
        return snprintf(dst, (size_t)dstsz, "stopped");
    osi_host_card_info(&ci);
    if (!ci.present)
        return snprintf(dst, (size_t)dstsz, "no card");
    if (!ci.link_up)
        return snprintf(dst, (size_t)dstsz, "link down");
    return snprintf(dst, (size_t)dstsz, "linked; drive %c: track %d", 'A' + ci.drive_sel,
                    ci.track);
}

/* ---- paths ----------------------------------------------------------------- */

const char *osisession_config_path(const osisession *s) { return s->config_dir; }
const char *osisession_data_path(const osisession *s) { return s->data_dir; }
const char *osisession_sd_path(const osisession *s) { return s->fujinet_sd; }

/* ---- debugger -------------------------------------------------------------- */

osidebug *osisession_debugger(osisession *s)
{
    return osidebug_get(s);
}
