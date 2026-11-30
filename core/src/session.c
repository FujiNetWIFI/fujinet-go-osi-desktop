/*
 * session.c -- the frontend contract (core/include/osisession.h) over the
 * Channel F host (core/osi/host.h): an F3850 console whose BIOS is either the
 * user's own imported dump or the app's stand-in, with the FujiNet cartridge in
 * its slot.
 *
 * The C modules beside it (settings, paths, media, roms, input, controls,
 * audio, gamepads, bindings) share the session struct through
 * session_internal.h; this file owns the lifecycle, the power cycles, the
 * cartridges, the BIOS and the cartridge status. Ported from the Arcadia
 * sibling's session.c, with the O2 sibling's BIOS handling.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "session_internal.h"
#include "bindings.h"
#include "osidebug.h"
#include "host.h"
#include "zipread.h"
#include "carts.h"
#include "fuji_mailbox.h"
#include "osimap.h"

/* The largest image a game cartridge can be: the 256K multi-game cartridge.
 * (The FujiNet cartridge serves 64K at most: osimap.h.) */
#define CART_MAX (0x40000u + 1u)

/* ---- the machines ----------------------------------------------------------- */

/* osi_machine_name() and osi_machine_is_pal() are the machine's (machine.c). */

static int clamp_machine(int machine)
{
    return machine >= 0 && machine < OSI_MACHINE_COUNT ? machine : OSI_MACHINE_OSI;
}

static int clamp_bios(int choice)
{
    return choice >= 0 && choice < OSI_BIOS_CHOICE_COUNT ? choice : OSI_BIOS_AUTO;
}

/* The picture's shape on the TV: the NTSC console draws its 102 x 58 cells
 * 2 x 4 pixels (204 x 232), the PAL ones 2 x 5 (204 x 290); a TV shows either
 * at 4:3. */
void osisession_display_aspect(int machine, int square_pixels, int *num, int *den)
{
    int n = 4, d = 3;

    if (square_pixels) {
        n = OSISESSION_FB_WIDTH;
        d = osi_machine_is_pal(clamp_machine(machine)) ? 290 : OSISESSION_FB_HEIGHT;
    }
    if (num) *num = n;
    if (den) *den = d;
}

/* ---- helpers shared with the C modules ----------------------------------- */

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
    snprintf(s->pad_event, sizeof s->pad_event, "%s", text ? text : "");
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

#ifdef OSI_GAMEPAD_STUB
int gamepad_start(struct osisession *s) { session_set_error(s, "gamepad support not built"); return -1; }
void gamepad_stop(struct osisession *s) { (void)s; }
int osisession_gamepad_count(osisession *s) { (void)s; return 0; }
int osisession_gamepad_name(osisession *s, int i, char *d, int n) { (void)s; (void)i; if (d && n > 0) d[0] = 0; return 0; }
void osisession_gamepad_assign(osisession *s, int i, int p) { (void)s; (void)i; (void)p; }
int osisession_gamepad_assignment(osisession *s, int i) { (void)s; (void)i; return -1; }
int osisession_gamepad_effective_port(osisession *s, int i) { (void)s; (void)i; return -1; }
unsigned osisession_gamepad_generation(osisession *s) { (void)s; return 0; }
void osisession_gamepad_capture_begin(osisession *s) { (void)s; }
void osisession_gamepad_capture_cancel(osisession *s) { (void)s; }
int osisession_gamepad_capture_poll(osisession *s, int *b) { (void)s; (void)b; return 0; }
#endif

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
    s->run_bios = -1;

    if (paths_init(s, paths ? paths->config_dir : NULL,
                   paths ? paths->data_dir : NULL) != 0) {
        osisession_free(s);
        return NULL;
    }
    roms_provision_embedded(s);
    settings_init(s);
    bindings_init(s);

    if (paths && paths->fujinet_lib) {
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
    pthread_cond_destroy(&s->pulse_cond);
    free(s);
}

void osisession_default_opts(osisession *s, osisession_start_opts *opts)
{
    memset(opts, 0, sizeof *opts);
    opts->machine = clamp_machine(osisession_get_int(s, "machine", OSI_MACHINE_OSI));
    opts->bios = clamp_bios(osisession_get_int(s, "bios", OSI_BIOS_AUTO));
    opts->right_stick = osisession_get_int(s, "right_stick", 1);
    opts->enable_fujinet = osisession_get_int(s, "enable_fujinet", 1);
    opts->external_fujinet = osisession_get_int(s, "fujinet_external", 0);
    opts->boip_connect = osisession_get_str(s, "fujinet_external_addr", NULL);
    opts->enable_audio = osisession_get_int(s, "enable_audio", 1);
    opts->enable_gamepad = osisession_get_int(s, "enable_gamepad", 1);
    opts->cart_path = osisession_get_str(s, "cart", NULL);
    if (opts->cart_path && !opts->cart_path[0])
        opts->cart_path = NULL;
}

/* ---- images: what a cartridge file is ---------------------------------------- */

typedef struct {
    int app;                  /* a FujiNet app: claims the mailbox */
    int type;                 /* osi_cart_type of a game (OSI_CART_FUJINET for an app) */
    int known;                /* a Videocart MAME's software list names */
    uint32_t size;
    osimap_plan_t plan;        /* what the FujiNet cartridge makes of the image */
    osimap_err_t plan_err;
} cart_info;

static int path_is_zip(const char *path)
{
    size_t n = strlen(path);
    return n > 4 && (!strcmp(path + n - 4, ".zip") || !strcmp(path + n - 4, ".ZIP"));
}

static int name_has_cart_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".bin") || !strcasecmp(dot, ".osi"));
}

/* A zip holding one cartridge image (MAME's softlist zips): the one entry
 * with a cartridge extension, or the only entry there is. */
static uint8_t *read_cart_zip(const char *path, uint32_t *len, char *why, int whysz)
{
    zipread *z = zipread_open(path);
    uint8_t *buf = NULL;
    int pick = -1, ncart = 0, nfile = 0, only = -1;

    if (!z) {
        snprintf(why, (size_t)whysz, "cannot read %s as a zip", path);
        return NULL;
    }
    for (int i = 0; i < zipread_count(z); i++) {
        const char *name = zipread_name(z, i);
        size_t nl = strlen(name);
        if (nl == 0 || name[nl - 1] == '/')
            continue;
        nfile++;
        only = i;
        if (name_has_cart_ext(name)) {
            ncart++;
            pick = i;
        }
    }
    if (ncart != 1 && !(ncart == 0 && nfile == 1)) {
        snprintf(why, (size_t)whysz, "%s must hold exactly one cartridge image (found %d)",
                 path, ncart ? ncart : nfile);
        zipread_close(z);
        return NULL;
    }
    if (pick < 0)
        pick = only;
    if (zipread_extract(z, pick, &buf, len, CART_MAX) != 0 || !buf || *len == 0) {
        snprintf(why, (size_t)whysz, "cannot extract the cartridge from %s", path);
        free(buf);
        buf = NULL;
    }
    zipread_close(z);
    return buf;
}

uint8_t *session_read_cart(const char *path, uint32_t *len, char *why, int whysz)
{
    FILE *f;
    uint8_t *buf;
    size_t got;

    if (path_is_zip(path))
        return read_cart_zip(path, len, why, whysz);
    f = fopen(path, "rb");
    if (!f) {
        snprintf(why, (size_t)whysz, "cannot open %s", path);
        return NULL;
    }
    buf = malloc(CART_MAX + 1);
    if (!buf) {
        fclose(f);
        snprintf(why, (size_t)whysz, "out of memory");
        return NULL;
    }
    got = fread(buf, 1, CART_MAX + 1, f);
    fclose(f);
    if (got == 0) {
        free(buf);
        snprintf(why, (size_t)whysz, "%s is empty", path);
        return NULL;
    }
    if (got >= CART_MAX) {
        free(buf);
        snprintf(why, (size_t)whysz,
                 "the image is larger than the cartridge can serve (%u bytes)",
                 (unsigned)(CART_MAX - 1));
        return NULL;
    }
    *len = (uint32_t)got;
    return buf;
}

/* Identify an image. A FujiNet app is one the cartridge firmware's own
 * planner says claims the mailbox (a 16K image, or 16K plus 8K pages, with
 * "FUJI" at $47FC); anything else is a game, which is the Videocart for its
 * contents (osi_cart_identify: by CRC against MAME's software list, else
 * MAME's by-path rule). 1 if the image can run, else 0 and why. */
static int analyse_image(const uint8_t *img, uint32_t len, cart_info *ci,
                         char *why, int whysz)
{
    const char *err = NULL;
    osi_cart_t tmp;

    memset(ci, 0, sizeof *ci);
    ci->size = len;
    if (why && whysz > 0)
        why[0] = '\0';
    ci->plan_err = osimap_plan(img, len, &ci->plan);
    if (ci->plan_err == OSIMAP_OK && ci->plan.mailbox_ok) {
        ci->app = 1;
        ci->type = OSI_CART_FUJINET;
        return 1;
    }
    ci->type = osi_cart_identify(img, len);
    ci->known = osi_cart_softlist_name(img, len) != NULL;
    if (osi_cart_init(&tmp, ci->type, img, len, &err) != 0) {
        if (why && whysz > 0)
            snprintf(why, (size_t)whysz, "%s", err ? err : "the cartridge cannot be mapped");
        return 0;
    }
    return 1;
}

static const char *osimap_strerror(osimap_err_t e)
{
    switch (e) {
    case OSIMAP_OK:       return "ok";
    case OSIMAP_EEMPTY:   return "the image is empty";
    case OSIMAP_ETOOBIG:  return "over 16 KB, and not a FujiNet app (16 KB plus whole 8 KB pages)";
    case OSIMAP_ENOSIG:   return "it has no $55 at $0800, so the BIOS would ignore it";
    case OSIMAP_ENOCLAIM: return "it has banked pages but does not claim the mailbox (\"FUJI\")";
    }
    return "the image cannot be mapped";
}

static int check_image(const char *path, cart_info *out, char *why, int whysz)
{
    uint8_t *img;
    uint32_t len = 0;
    char err[256];
    char abs[OSI_PATH_MAX];
    cart_info ci;
    int ok;

    if (why && whysz > 0)
        why[0] = '\0';
    memset(&ci, 0, sizeof ci);
    if (out)
        *out = ci;
    if (!path || !*path)
        return 0;
    path = paths_resolve(path, abs, sizeof abs);
    img = session_read_cart(path, &len, err, sizeof err);
    if (!img) {
        if (why && whysz > 0)
            snprintf(why, (size_t)whysz, "%s", err);
        return 0;
    }
    ok = analyse_image(img, len, &ci, why, whysz);
    free(img);
    if (out)
        *out = ci;
    return ok;
}

int osisession_check_cart(const char *path, char *why, int whysz)
{
    return check_image(path, NULL, why, whysz);
}

int osisession_cart_is_app(const char *path)
{
    cart_info ci;
    return check_image(path, &ci, NULL, 0) && ci.app;
}

/* Whether the FujiNet cartridge can serve the image (a network boot of it
 * from the SD folder, Import Cartridge to SD): a flat image of up to 16K with
 * the $55 signature, or a FujiNet app. A Videocart that carries RAM or
 * banking of its own (Maze and Hangman's 2102, Chess's 2K, the multi-game
 * cartridges) cannot run there, and says why. A game that runs from the slot
 * as its own cartridge but is not one of those still goes in. */
int session_cart_plan_check(const char *path, char *why, int whysz)
{
    cart_info ci;
    const char *reason = NULL;

    if (!check_image(path, &ci, why, whysz))
        return 0;
    if (ci.known && !ci.app) {
        switch (ci.type) {
        case OSI_CART_MAZE:
        case OSI_CART_HANGMAN:
            reason = "it has a 2102 RAM on the cartridge, which the FujiNet cartridge does not";
            break;
        case OSI_CART_CHESS:
            reason = "it has 2 KB of RAM at $2800, which the FujiNet cartridge does not serve";
            break;
        case OSI_CART_MULTI_OLD:
        case OSI_CART_MULTI:
            reason = "it is a banked multi-game cartridge, which the FujiNet cartridge cannot serve";
            break;
        default:
            break;
        }
    }
    if (!reason && ci.plan_err != OSIMAP_OK)
        reason = osimap_strerror(ci.plan_err);
    if (reason) {
        if (why && whysz > 0)
            snprintf(why, (size_t)whysz, "the FujiNet cartridge cannot serve it: %s", reason);
        return 0;
    }
    return 1;
}

/* What the console would be missing to run this image (NULL: just power on)
 * with the BIOS imported now: 1 if it can, else 0 and why. A game calls the
 * console's BIOS routines, which the stand-in does not have; CONFIG and the
 * FujiNet apps run on either. */
static int requirements(struct osisession *s, int machine, int bios,
                        const cart_info *ci, char *why, int whysz)
{
    if (!ci || ci->app || roms_bios_for(s, machine, bios) >= 0)
        return 1;
    if (bios == OSI_BIOS_STANDIN && roms_bios_for(s, machine, OSI_BIOS_AUTO) >= 0)
        snprintf(why, (size_t)whysz,
                 "This cartridge needs the console's BIOS, which is switched off in "
                 "Preferences (Machine > BIOS).");
    else
        snprintf(why, (size_t)whysz,
                 "This cartridge needs the console's BIOS. Use Import BIOS... to add "
                 "your own copy (CONFIG and the FujiNet apps run without it).");
    return 0;
}

/* ---- powering the machine -------------------------------------------------------- */

/* Bring the machine up with s->opts and the given image (NULL: CONFIG). */
static int host_up(struct osisession *s, const char *cart_path)
{
    osi_host_opts_t ho;
    cart_info ci;
    uint8_t *cart = NULL, *lo = NULL, *hi = NULL;
    uint32_t cart_len = 0, lo_len = 0, hi_len = 0;
    char why[256];
    int rc, bios_id;

    memset(&ho, 0, sizeof ho);
    memset(&ci, 0, sizeof ci);

    if (cart_path && *cart_path) {
        cart = session_read_cart(cart_path, &cart_len, why, sizeof why);
        if (!cart) {
            session_set_error(s, "%s", why);
            return -1;
        }
        if (!analyse_image(cart, cart_len, &ci, why, sizeof why)) {
            session_set_error(s, "%s", why);
            free(cart);
            return -1;
        }
        if (!requirements(s, s->opts.machine, s->opts.bios, &ci, why, sizeof why)) {
            session_set_error(s, "%s", why);
            s->refused_bios = 1;
            snprintf(s->refused_why, sizeof s->refused_why, "%s", why);
            free(cart);
            return -1;
        }
    }

    /* the console's BIOS: the user's own two ROMs, or the stand-in */
    bios_id = roms_bios_for(s, s->opts.machine, s->opts.bios);
    if (bios_id >= 0) {
        lo = roms_load(s, bios_id, &lo_len);
        hi = roms_load(s, OSI_ROM_SL31254, &hi_len);
        if (!lo || !hi) {
            free(lo);
            free(hi);
            lo = hi = NULL;
            bios_id = -1;
        }
    }

    /* The cartridge dials FujiNet's BoIP port -- the in-process runtime's,
     * or a standalone fujinet-pc's when the runtime is switched off or
     * external. A session whose FujiNet is disabled outright (fujinet_lib "",
     * the tests) dials nothing, so it can never pick up someone else's FujiNet
     * (and Windows' two-second refusal of a closed port never holds up
     * power-on). */
    if (s->fujinet_disabled)
        s->boip_endpoint[0] = '\0';
    ho.machine = s->opts.machine;
    ho.bios_lo = lo;
    ho.bios_hi = hi;
    ho.bios_id = bios_id;
    ho.cart = cart;
    ho.cart_size = cart_len;
    ho.cart_type = cart ? ci.type : OSI_CART_FUJINET;
    ho.cart_app = cart ? ci.app != 0 : true;
    ho.boip_hostport = s->boip_endpoint;
    ho.cart_sync = getenv("OSI_CART_SYNC") != NULL;

    rc = osi_host_start(&ho);
    if (rc != 0) {
        session_set_error(s, "%s", osi_host_last_error());
    } else {
        s->run_machine = s->opts.machine;
        s->run_game = cart && !ci.app;
        s->run_bios = bios_id;
        s->refused_bios = 0;
        input_after_power_cycle(s);
    }
    free(cart);
    free(lo);
    free(hi);
    return rc;
}

/* The machine options the settings name now: an Import BIOS or a Preferences
 * change takes effect at the next power cycle, which reads them here. */
static void reload_machine_opts(struct osisession *s)
{
    s->opts.machine = clamp_machine(osisession_get_int(s, "machine", s->opts.machine));
    s->opts.bios = clamp_bios(osisession_get_int(s, "bios", s->opts.bios));
    s->opts.right_stick = osisession_get_int(s, "right_stick", s->opts.right_stick);
}

/* A power cycle: the machine and the cartridge come up fresh; FujiNet stays
 * up. `cart_path` NULL boots CONFIG. */
static int power_cycle(struct osisession *s, const char *cart_path)
{
    int rc;

    reload_machine_opts(s);

    osidebug_before_power_cycle(s);
    osi_host_stop();
    /* held until the debugger's hook is in, so an open window stops the
     * machine on its first instruction */
    osi_host_lock();
    rc = host_up(s, cart_path);
    if (rc != 0 && cart_path) {
        /* whatever was running is gone: put CONFIG back */
        char err[256];
        snprintf(err, sizeof err, "%s", s->last_error);
        host_up(s, NULL);
        snprintf(s->last_error, sizeof s->last_error, "%s", err);
    }
    osidebug_after_power_cycle(s);
    osi_host_unlock();
    return rc;
}

static void set_cart(struct osisession *s, const char *path)
{
    if (path && *path)
        snprintf(s->cart_path, sizeof s->cart_path, "%s", path);
    else
        s->cart_path[0] = '\0';
    s->opts.cart_path = s->cart_path[0] ? s->cart_path : NULL;
    osisession_set_str(s, "cart", s->cart_path);
}

static void adopt_opts(struct osisession *s, const osisession_start_opts *opts)
{
    s->opts = *opts;
    s->opts.machine = clamp_machine(opts->machine);
    s->opts.bios = clamp_bios(opts->bios);
    if (opts->cart_path) {
        char abs[OSI_PATH_MAX];
        snprintf(s->cart_path, sizeof s->cart_path, "%s",
                 paths_resolve(opts->cart_path, abs, sizeof abs));
    } else
        s->cart_path[0] = '\0';
    s->opts.cart_path = s->cart_path[0] ? s->cart_path : NULL;
    snprintf(s->boip_addr, sizeof s->boip_addr, "%s",
             opts->boip_connect ? opts->boip_connect : "");
    s->opts.boip_connect = s->boip_addr;
}

int osisession_start(osisession *s, const osisession_start_opts *opts)
{
    osisession_start_opts local;

    if (s->running)
        return 0;
    s->last_error[0] = '\0';

    if (!opts) {
        osisession_default_opts(s, &local);
        opts = &local;
    }
    adopt_opts(s, opts);

    s->refused_bios = 0;
    input_clear(s);
    osidebug_trace_fujinet(s);

    /* An external FujiNet is dialed at the address the settings name; a bad
     * address is an error, not a silent fall back to the built-in one. */
    s->fujinet_external = 0;
    snprintf(s->boip_endpoint, sizeof s->boip_endpoint, "127.0.0.1:%d",
             OSISESSION_BOIP_PORT);
    if (s->opts.external_fujinet && !s->fujinet_disabled) {
        char host[64];
        int port;

        if (osisession_parse_hostport(s->opts.boip_connect, host, sizeof host,
                                          &port) != 0) {
            session_set_error(s, "\"%s\" is not an address:port for the "
                              "external FujiNet (example: 127.0.0.1:%d)",
                              s->opts.boip_connect ? s->opts.boip_connect : "",
                              OSISESSION_BOIP_PORT);
            return -1;
        }
        s->fujinet_external = 1;
        snprintf(s->boip_endpoint, sizeof s->boip_endpoint, "%s:%d", host,
                 port);
    }

    /* FujiNet FIRST: it listens and the cartridge dials in, so the listener
     * has to exist before the machine's first transaction or the CONFIG
     * client boots reporting no link. Failing to start is NOT fatal (the
     * cartridge also redials when a transaction finds the link down). An
     * external FujiNet is someone else's to start. */
    if (s->opts.enable_fujinet && !s->fujinet_disabled && !s->fujinet_external) {
        if (fujinet_start(s) == 0)
            fujinet_wait_for_boip(s, 3000);
    }

    /* A remembered cartridge that no longer loads (moved, an image the
     * console cannot take, a game whose BIOS has gone) must not leave the app
     * unbootable: fall back to CONFIG and say why. */
    osi_host_lock();                    /* see power_cycle */
    if (host_up(s, s->opts.cart_path) != 0) {
        if (s->opts.cart_path) {
            fprintf(stderr, "osi: %s: %s; booting CONFIG\n", s->cart_path, s->last_error);
            set_cart(s, NULL);
            if (host_up(s, NULL) != 0) {
                osi_host_unlock();
                fujinet_stop(s);
                return -1;
            }
        } else {
            osi_host_unlock();
            fujinet_stop(s);
            return -1;
        }
    }

    s->running = 1;
    osidebug_after_power_cycle(s);
    osi_host_unlock();

    if (s->opts.enable_gamepad && gamepad_start(s) != 0) {
        fprintf(stderr, "osi: gamepads unavailable (%s)\n", s->last_error);
        s->last_error[0] = '\0';
    }
    if (s->opts.enable_audio && audio_start(s) != 0) {
        fprintf(stderr, "osi: audio unavailable (%s); continuing silent\n", s->last_error);
        s->last_error[0] = '\0';
    }
    return 0;
}

void osisession_stop(osisession *s)
{
    if (!s->running)
        return;
    audio_stop(s);
    gamepad_stop(s);
    input_stop(s);
    osidebug_before_power_cycle(s);
    osi_host_stop();
    fujinet_stop(s);
    s->fujinet_external = 0;
    s->run_bios = -1;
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

    osisession_settings_flush(s);
    osisession_default_opts(s, &opts);
    if (!s->running)
        return osisession_start(s, &opts);

    /* FujiNet or the device toggles change what runs beside the machine:
     * a full restart. Anything else is a machine option: a power cycle. */
    if (!!opts.enable_fujinet != !!s->opts.enable_fujinet ||
        !!opts.external_fujinet != !!s->opts.external_fujinet ||
        strcmp(opts.boip_connect ? opts.boip_connect : "", s->boip_addr) ||
        !!opts.enable_audio != !!s->opts.enable_audio ||
        !!opts.enable_gamepad != !!s->opts.enable_gamepad) {
        osisession_stop(s);
        return osisession_start(s, &opts);
    }
    adopt_opts(s, &opts);
    return power_cycle(s, s->opts.cart_path);
}

/* ---- cartridges ------------------------------------------------------------ */

int osisession_load_cart(osisession *s, const char *path)
{
    char why[256];
    char abs[OSI_PATH_MAX];
    cart_info ci;

    if (!s->running || !path || !*path)
        return -1;
    path = paths_resolve(path, abs, sizeof abs);
    /* refuse before touching the running machine */
    if (!check_image(path, &ci, why, sizeof why)) {
        session_set_error(s, "%s", why);
        return -1;
    }
    /* A game calls BIOS routines the stand-in does not have: judge by the
     * machine and BIOS settings the power cycle will read. */
    if (!requirements(s, clamp_machine(osisession_get_int(s, "machine", s->opts.machine)),
                      clamp_bios(osisession_get_int(s, "bios", s->opts.bios)), &ci,
                      why, sizeof why)) {
        session_set_error(s, "%s", why);
        s->refused_bios = 1;
        snprintf(s->refused_why, sizeof s->refused_why, "%s", why);
        return -1;
    }
    if (power_cycle(s, path) != 0) {
        set_cart(s, NULL);
        return -1;
    }
    set_cart(s, path);
    return 0;
}

const char *osisession_cart_path(const osisession *s)
{
    return s->cart_path;
}

int osisession_reset(osisession *s)
{
    if (!s->running)
        return -1;
    osi_host_reset_pulse();
    return 0;
}

int osisession_reset_to_config(osisession *s)
{
    if (!s->running)
        return -1;
    set_cart(s, NULL);
    return power_cycle(s, NULL);
}

int osisession_eject(osisession *s)
{
    return osisession_reset_to_config(s);
}

/* What the running configuration lacks: the stand-in met a game or a BIOS
 * routine it does not have (the host saw it), or a game was refused for want
 * of the BIOS. The refusal clears when the BIOS has since been imported, and
 * everything at the next power cycle that has it. */
unsigned osisession_missing(osisession *s)
{
    char why[160];
    unsigned missing = 0;

    if (s->running)
        missing = osi_host_missing(why, sizeof why);
    if (s->refused_bios && osisession_have_bios(s, clamp_machine(
            osisession_get_int(s, "machine", s->opts.machine))))
        s->refused_bios = 0;
    if (s->refused_bios)
        missing |= OSI_MISSING_BIOS;
    return missing;
}

int osisession_needs_bios(osisession *s)
{
    return (osisession_missing(s) & OSI_MISSING_BIOS) != 0;
}

int osisession_missing_reason(osisession *s, char *dst, int dstsz)
{
    char why[256] = "";

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    if (s->running && (osi_host_missing(why, sizeof why) & OSI_MISSING_BIOS) && why[0])
        return snprintf(dst, (size_t)dstsz, "%s", why);
    if (osisession_needs_bios(s))
        return snprintf(dst, (size_t)dstsz, "%s", s->refused_why);
    return 0;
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

/* ---- video / audio --------------------------------------------------------- */

int osisession_copy_frame(osisession *s, uint32_t *dst, uint64_t *serial_inout)
{
    if (!s->running)
        return 0;
    return osi_host_frame_copy(dst, serial_inout);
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
    const int machine = s->running ? s->run_machine
        : clamp_machine(osisession_get_int(s, "machine", OSI_MACHINE_OSI));
    return osi_machine_is_pal(machine) ? 50 : 60;
}

void osisession_notify_vsync(osisession *s, int64_t frame_time_ns)
{
    if (s->running)
        osi_host_notify_vsync(frame_time_ns);
}

int osisession_render_audio(osisession *s, float *out, int nframes)
{
    int got = 0;

    if (nframes <= 0)
        return 0;
    if (s->running)
        got = osi_host_audio_copy(out, nframes);
    if (got < nframes)
        memset(out + 2 * got, 0, sizeof(float) * 2 * (size_t)(nframes - got));
    {
        const float gain = (float)osisession_get_int(s, "volume", 100) / 100.0f;
        if (gain < 0.999f)
            for (int i = 0; i < 2 * got; i++)
                out[i] *= gain;
    }
    return nframes;
}

void osisession_set_volume(osisession *s, int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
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

int osisession_parse_hostport(const char *text, char *host, int hostsz,
                              int *port)
{
    char buf[80], *colon, *end;
    const char *name = "127.0.0.1";
    long num = OSISESSION_BOIP_PORT;
    size_t len, i;

    if (!text) text = "";
    while (*text == ' ' || *text == '\t') text++;
    len = strlen(text);
    while (len && (text[len - 1] == ' ' || text[len - 1] == '\t' ||
                   text[len - 1] == '\n' || text[len - 1] == '\r'))
        len--;
    if (len >= sizeof buf) return -1;
    memcpy(buf, text, len);
    buf[len] = '\0';

    if (len) {
        colon = strrchr(buf, ':');
        if (colon) {
            *colon = '\0';
            name = buf;
            if (!*name) return -1;
            text = colon + 1;
        } else {
            text = buf;
        }
        if (!*text) return -1;
        num = strtol(text, &end, 10);
        if (*end || num < 1 || num > 65535) return -1;
        if (colon) {
            /* A host name or an IPv4 literal: letters, digits, '-', '_' and
             * '.'; a name of only digits and dots must be a whole address. */
            int digits_only = 1, octet[4], used = 0, k;
            for (i = 0; name[i]; i++) {
                char ch = name[i];
                int alnum = (ch >= '0' && ch <= '9') ||
                            (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
                if (!alnum && ch != '-' && ch != '_' && ch != '.') return -1;
                if (!(ch >= '0' && ch <= '9') && ch != '.') digits_only = 0;
            }
            if (name[0] == '.' || name[i - 1] == '.' || strstr(name, "..")) return -1;
            if (digits_only) {
                if (sscanf(name, "%d.%d.%d.%d%n", &octet[0], &octet[1],
                           &octet[2], &octet[3], &used) != 4 || name[used])
                    return -1;
                for (k = 0; k < 4; k++)
                    if (octet[k] < 0 || octet[k] > 255) return -1;
            }
        }
    }
    if ((int)strlen(name) >= hostsz) return -1;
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
    return s->boip_endpoint[0] ? s->boip_endpoint : "127.0.0.1:" "11526";
}

int osisession_cart_link_up(osisession *s)
{
    osi_cart_status_t st;
    if (!s->running)
        return -1;
    osi_host_cart_status(&st);
    return st.link_up ? 1 : 0;
}

int osisession_cart_status(osisession *s, char *dst, int dstsz)
{
    osi_cart_status_t st;

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    if (!s->running)
        return snprintf(dst, (size_t)dstsz, "stopped");
    /* a game's own cartridge has no mailbox and no FujiNet behind it */
    if (s->run_game)
        return snprintf(dst, (size_t)dstsz, "game running; mailbox closed");
    osi_host_cart_status(&st);
    if (!st.powered)
        return snprintf(dst, (size_t)dstsz, "starting");
    if (st.boot_state == FN_BOOT_XFER)
        return snprintf(dst, (size_t)dstsz, "loading %d%%", st.boot_pct);
    if (!st.mailbox)
        return snprintf(dst, (size_t)dstsz, "game running; mailbox closed");
    if (st.link_up)
        return snprintf(dst, (size_t)dstsz,
                        (st.status & FN_R_STATUS_BUSY) ? "connected (busy)" : "connected");
    return snprintf(dst, (size_t)dstsz, "link down");
}

int osisession_cart_booted_game(osisession *s)
{
    osi_cart_status_t st;
    if (!s->running)
        return 0;
    if (s->run_game)
        return 1;
    osi_host_cart_status(&st);
    return st.booted_game ? 1 : 0;
}

/* "Videocart, 4 KB" for a plain game (and for an image MAME's software list
 * does not name: the by-path rule's RAM is harmless to it), "Maze (2102 RAM)"
 * and the like for the cartridges with hardware of their own. */
int osisession_cart_type_name(osisession *s, char *dst, int dstsz)
{
    osi_cart_status_t st;
    osi_cart_t *c;
    int type = OSI_CART_NONE, known = 0;
    uint32_t size = 0;
    char what[96];

    if (!dst || dstsz <= 0)
        return 0;
    dst[0] = '\0';
    if (!s->running)
        return 0;

    memset(&st, 0, sizeof st);
    if (!s->run_game)
        osi_host_cart_status(&st);
    osi_host_lock();
    c = osi_host_cart();
    if (c) {
        type = c->type;
        size = c->rom_size;
        known = c->rom && osi_cart_softlist_name(c->rom, c->rom_size) != NULL;
    }
    osi_host_unlock();

    if (s->run_game || (type != OSI_CART_FUJINET && type != OSI_CART_NONE)) {
        const char *name = known && type != OSI_CART_STD ? osi_cart_type_name(type) : "Videocart";

        if (size >= 1024)
            snprintf(what, sizeof what, "%s, %u KB", name, (unsigned)((size + 1023) / 1024));
        else
            snprintf(what, sizeof what, "%s", name);
    } else if (!st.booted_game) {
        snprintf(what, sizeof what, "FujiNet CONFIG");
    } else if (st.mailbox) {
        snprintf(what, sizeof what, "FujiNet app");
    } else {
        snprintf(what, sizeof what, "FujiNet cartridge, game");
    }
    return snprintf(dst, (size_t)dstsz, "%s", what);
}

/* ---- paths ----------------------------------------------------------------- */

const char *osisession_config_path(const osisession *s) { return s->config_dir; }
const char *osisession_data_path(const osisession *s) { return s->data_dir; }
const char *osisession_carts_path(const osisession *s) { return s->carts_dir; }
const char *osisession_sd_path(const osisession *s) { return s->fujinet_sd; }

/* ---- debugger -------------------------------------------------------------- */

osidebug *osisession_debugger(osisession *s)
{
    return osidebug_get(s);
}
