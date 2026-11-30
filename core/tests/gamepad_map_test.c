/*
 * gamepad_map_test -- the gamepad layer end to end with an SDL3 virtual
 * gamepad: hot-plug pickup, the default mapping onto the hand controller (the
 * D-pad and the left stick tilt the stick, the shoulders twist, East pulls and
 * South pushes, the right stick works the knob's other axes, and not with
 * "right_stick" off), a button rebound to a console button (TIME) and to the
 * console's RESET, the sources not stepping on each other, and hot-unplug
 * releasing everything the pad held -- with no hardware and no human. Then
 * the pad's port assignment: written to the settings ("pad_assign") when
 * made, restored when a new session (a restart) finds the pad again, found
 * through a stale GUID by the name, kept through garbage, and removed by
 * Automatic.
 *
 * What the pad holds is read back through osisession_buttons_held,
 * osisession_key_held and osisession_switch_held, which report the same
 * per-source bits the machine is driven from. SKIPs (77) where SDL has no
 * virtual joysticks or a machine's real pads leave no port free.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "osisession.h"
#include "test_tmpdir.h"

#define PAD_NAME "ositest virtual pad"

static int failures;
static int vport;   /* the controller (player - 1) the virtual pad was given */

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) failures++;
}

static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

/* The pad thread syncs devices a few times a second and polls state
 * faster; give it two seconds. */
static void expect(osisession *s, unsigned want, int key, int reset, const char *what)
{
    unsigned held = 0;
    int k = 0, r = 0;
    for (int i = 0; i < 100; i++) {
        held = osisession_buttons_held(s, vport);
        k = osisession_key_held(s, OSI_KEY_TIME);
        r = osisession_switch_held(s, OSI_SW_RESET);
        if (held == want && k == key && r == reset) {
            printf("ok: %s\n", what);
            return;
        }
        sleep_ms(20);
    }
    printf("FAIL: %s (held %02X want %02X, button TIME %d/%d, RESET %d/%d)\n", what, held, want, k, key, r, reset);
    failures++;
}

#define B(a) (1u << (a))

/* A session on paths' directories with only the gamepad thread. */
static osisession *session_up(osisession_paths *paths)
{
    osisession *ses = osisession_new(paths);
    osisession_start_opts opts;
    if (!ses)
        return NULL;
    osisession_default_opts(ses, &opts);
    opts.enable_fujinet = 0;
    opts.enable_audio = 0;
    opts.enable_gamepad = 1;
    if (osisession_start(ses, &opts) != 0) {
        printf("FAIL: start: %s\n", osisession_last_error(ses));
        osisession_free(ses);
        return NULL;
    }
    return ses;
}

/* The virtual pad's slot now, or -1. */
static int pad_slot_now(osisession *ses)
{
    for (int idx = 0; idx < osisession_gamepad_count(ses); idx++) {
        char name[64];
        osisession_gamepad_name(ses, idx, name, sizeof name);
        if (strcmp(name, PAD_NAME) == 0)
            return idx;
    }
    return -1;
}

/* The virtual pad's slot once the pad thread has found it (polled, up to
 * five seconds: a slow runner is slow to enumerate), or -1. */
static int wait_for_pad(osisession *ses)
{
    int idx = pad_slot_now(ses);
    for (int tries = 0; tries < 250 && idx < 0; tries++) {
        sleep_ms(20);
        idx = pad_slot_now(ses);
    }
    return idx;
}

/* The pad_assign setting with the pad's entry in it? */
static int has_entry(osisession *ses, const char *guid, int port)
{
    char want[160];
    snprintf(want, sizeof want, "%s|%s=%d", guid, PAD_NAME, port);
    return strstr(osisession_get_str(ses, "pad_assign", ""), want) != NULL;
}

/* A pad's port assignment survives a restart. The virtual pad stays attached
 * across the sessions (SDL is held open by the caller). */
static void persistence(osisession_paths *paths)
{
    SDL_VirtualJoystickDesc desc;
    SDL_JoystickID vid;
    osisession *ses;
    char guid[64];
    int idx, want, auto_port;

    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = PAD_NAME;
    vid = SDL_AttachVirtualJoystick(&desc);
    if (!vid) {
        printf("FAIL: the virtual pad would not attach again: %s\n", SDL_GetError());
        failures++;
        return;
    }
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(vid), guid, sizeof guid);

    ses = session_up(paths);
    if (!ses) { failures++; SDL_DetachVirtualJoystick(vid); return; }
    idx = wait_for_pad(ses);
    check(idx >= 0, "persistence: the pad is picked up");
    if (idx < 0) { osisession_free(ses); SDL_DetachVirtualJoystick(vid); return; }
    check(osisession_gamepad_assignment(ses, idx) == -1, "a pad nobody assigned is automatic");
    check(strstr(osisession_get_str(ses, "pad_assign", ""), guid) == NULL, "and has no entry");
    auto_port = osisession_gamepad_effective_port(ses, idx);
    want = auto_port == 0 ? 1 : 0;

    osisession_gamepad_assign(ses, idx, want);
    check(osisession_gamepad_assignment(ses, idx) == want
          && osisession_gamepad_effective_port(ses, idx) == want, "assigning drives the other port");
    check(has_entry(ses, guid, want), "and writes <guid>|<name>=<port> to pad_assign");

    /* the file itself, not just the in-memory store */
    {
        char path[600], line[2048];
        int found = 0;
        FILE *fil;
        snprintf(path, sizeof path, "%s/settings.ini", paths->config_dir);
        fil = fopen(path, "r");
        if (fil) {
            while (fgets(line, sizeof line, fil))
                if (!strncmp(line, "pad_assign=", 11) && strstr(line, guid))
                    found = 1;
            fclose(fil);
        }
        check(found, "the settings file on disk holds it");
    }

    /* restart: a new session on the same settings */
    osisession_free(ses);
    ses = session_up(paths);
    if (!ses) { failures++; SDL_DetachVirtualJoystick(vid); return; }
    idx = wait_for_pad(ses);
    check(idx >= 0, "restart: the pad is picked up again");
    if (idx >= 0) {
        check(osisession_gamepad_assignment(ses, idx) == want, "the assignment is restored on device add");
        check(osisession_gamepad_effective_port(ses, idx) == want, "and the pad drives that port");
    }

    /* a stale GUID (another USB port): the name finds the entry. Rewrite the
     * stored GUID, restart. */
    {
        char text[300];
        snprintf(text, sizeof text, "ffffffffffffffffffffffffffffffff|%s=%d", PAD_NAME, want);
        osisession_set_str(ses, "pad_assign", text);
    }
    osisession_free(ses);
    ses = session_up(paths);
    if (!ses) { failures++; SDL_DetachVirtualJoystick(vid); return; }
    idx = wait_for_pad(ses);
    check(idx >= 0 && osisession_gamepad_assignment(ses, idx) == want,
          "a different GUID with the same name gets the assignment too");

    /* Automatic removes the entry, and the next run starts automatic */
    osisession_gamepad_assign(ses, idx, want);   /* back under its own GUID */
    check(has_entry(ses, guid, want), "assigned under the pad's own GUID again");
    osisession_gamepad_assign(ses, idx, -1);
    check(osisession_gamepad_assignment(ses, idx) == -1, "Automatic: no explicit port");
    check(strstr(osisession_get_str(ses, "pad_assign", ""), PAD_NAME) == NULL,
          "and the entry is gone from pad_assign");
    osisession_free(ses);
    ses = session_up(paths);
    if (!ses) { failures++; SDL_DetachVirtualJoystick(vid); return; }
    idx = wait_for_pad(ses);
    check(idx >= 0 && osisession_gamepad_assignment(ses, idx) == -1
          && osisession_gamepad_effective_port(ses, idx) == auto_port, "after a restart it is automatic again");

    /* garbage in the setting is ignored, silently */
    osisession_set_str(ses, "pad_assign", ";;|=;zz|x=9;%%%;" "00000000000000000000000000000000|" PAD_NAME "=7");
    osisession_free(ses);
    ses = session_up(paths);
    if (!ses) { failures++; SDL_DetachVirtualJoystick(vid); return; }
    idx = wait_for_pad(ses);
    check(idx >= 0 && osisession_gamepad_assignment(ses, idx) == -1,
          "a malformed or out-of-range pad_assign leaves the pad automatic");
    osisession_gamepad_assign(ses, idx, want);
    check(has_entry(ses, guid, want), "and a new assignment still writes");
    osisession_gamepad_assign(ses, idx, -1);

    /* a hot replug within a run restores it too */
    osisession_gamepad_assign(ses, idx, want);
    SDL_DetachVirtualJoystick(vid);
    for (int tries = 0; tries < 250 && pad_slot_now(ses) >= 0; tries++)
        sleep_ms(20);
    check(pad_slot_now(ses) < 0, "unplugged: the pad is gone");
    vid = SDL_AttachVirtualJoystick(&desc);
    idx = vid ? wait_for_pad(ses) : -1;
    check(idx >= 0 && osisession_gamepad_assignment(ses, idx) == want, "unplugged and plugged back in: the port comes back");
    osisession_gamepad_assign(ses, idx, -1);

    osisession_free(ses);
    if (vid)
        SDL_DetachVirtualJoystick(vid);
}

int main(void)
{
    char cfg[512], data[512];
    osisession_paths p;
    osisession *s;
    osisession_start_opts o;
    SDL_VirtualJoystickDesc desc;
    SDL_JoystickID vid;
    SDL_Joystick *vj;
    int i, baseline;

    /* held open for the whole run: a session stopping must not take the
     * virtual pads with it (the persistence tests restart sessions) */
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
        return 1;
    test_tmpdir(cfg, sizeof cfg, "gmcfg");
    test_tmpdir(data, sizeof data, "gmdata");
    memset(&p, 0, sizeof p);
    p.config_dir = cfg;
    p.data_dir = data;
    p.fujinet_lib = "";      /* the pad only */
    s = osisession_new(&p);
    if (!s)
        return 1;
    osisession_default_opts(s, &o);
    o.enable_fujinet = 0;
    o.enable_audio = 0;
    o.enable_gamepad = 1;
    if (osisession_start(s, &o) != 0) {
        printf("FAIL: start: %s\n", osisession_last_error(s));
        return 1;
    }

    /* Real pads may already be attached: let the first device scan find
     * them, so the virtual one is known by the slot it adds. */
    sleep_ms(700);
    baseline = osisession_gamepad_count(s);

    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = PAD_NAME;
    vid = SDL_AttachVirtualJoystick(&desc);
    if (!vid) {
        printf("SKIP: no virtual joysticks here: %s\n", SDL_GetError());
        osisession_free(s);
        return 77;
    }
    vj = SDL_OpenJoystick(vid);
    if (!vj)
        return 1;

    for (i = 0; i < 100 && osisession_gamepad_count(s) <= baseline; i++)
        sleep_ms(20);
    vport = -1;
    for (i = 0; i < osisession_gamepad_count(s); i++) {
        char name[64];
        osisession_gamepad_name(s, i, name, sizeof name);
        if (strcmp(name, PAD_NAME) == 0)
            vport = osisession_gamepad_effective_port(s, i);
    }
    if (vport < 0 || vport > 1) {
        printf("%s: the virtual pad got no port (%d; real pads attached?)\n",
               vport < 0 && osisession_gamepad_count(s) <= baseline ? "FAIL" : "SKIP", vport);
        SDL_CloseJoystick(vj);
        SDL_DetachVirtualJoystick(vid);
        osisession_free(s);
        return osisession_gamepad_count(s) <= baseline ? 1 : 77;
    }
    printf("ok: the virtual pad was picked up as player %d\n", vport + 1);

    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_SOUTH, true);
    expect(s, B(OSI_ACT_PUSH), 0, 0, "South pushes the knob");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_SOUTH, false);
    expect(s, 0, 0, 0, "released");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_EAST, true);
    expect(s, B(OSI_ACT_PULL), 0, 0, "East pulls it");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_SOUTH, true);
    expect(s, 0, 0, 0, "pull and push together cancel");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_EAST, false);
    expect(s, B(OSI_ACT_PUSH), 0, 0, "and push is back once pull lets go");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_SOUTH, false);

    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true);
    expect(s, B(OSI_ACT_TWIST_CCW), 0, 0, "the left shoulder twists counter-clockwise");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
    expect(s, B(OSI_ACT_TWIST_CW), 0, 0, "the right shoulder twists clockwise");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false);
    expect(s, 0, 0, 0, "released");

    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_UP, true);
    expect(s, B(OSI_ACT_FORWARD), 0, 0, "D-pad up is forward");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
    expect(s, B(OSI_ACT_FORWARD) | B(OSI_ACT_LEFT), 0, 0, "up and left together are a diagonal");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
    expect(s, B(OSI_ACT_LEFT), 0, 0, "up and down together cancel");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_UP, false);
    expect(s, B(OSI_ACT_LEFT) | B(OSI_ACT_BACK), 0, 0, "and down is back once up lets go");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_DOWN, false);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
    expect(s, 0, 0, 0, "released");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true);
    expect(s, B(OSI_ACT_RIGHT), 0, 0, "D-pad right is right");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false);
    expect(s, 0, 0, 0, "released");

    /* the left stick is an eight-way switch: half deflection engages */
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 20000);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, -32768);
    expect(s, B(OSI_ACT_RIGHT) | B(OSI_ACT_FORWARD), 0, 0, "the stick right and up is the stick right and forward");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
    expect(s, B(OSI_ACT_FORWARD), 0, 0, "the D-pad is its own source: left cancels the stick's right");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 0);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, 0);
    expect(s, 0, 0, 0, "the stick centred: nothing held");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 12000);   /* 0.37: under half */
    expect(s, 0, 0, 0, "a third of the way is not enough");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 17000);   /* 0.52 */
    expect(s, B(OSI_ACT_RIGHT), 0, 0, "past half it is");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 13000);   /* 0.40: between exit and enter */
    expect(s, B(OSI_ACT_RIGHT), 0, 0, "and it holds until it falls below 0.35");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 9000);    /* 0.27 */
    expect(s, 0, 0, 0, "then lets go");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 0);

    /* the right stick is the knob's other axes: x twists, y pulls (up) and pushes (down) */
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 20000);
    expect(s, B(OSI_ACT_TWIST_CW), 0, 0, "the right stick right twists clockwise");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, -20000);
    expect(s, B(OSI_ACT_TWIST_CCW), 0, 0, "left twists counter-clockwise");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 0);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, -32768);
    expect(s, B(OSI_ACT_PULL), 0, 0, "up pulls");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, 32767);
    expect(s, B(OSI_ACT_PUSH), 0, 0, "down pushes");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 20000);
    expect(s, B(OSI_ACT_PUSH) | B(OSI_ACT_TWIST_CW), 0, 0, "twisting and pushing at once are two contacts");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 0);
    expect(s, B(OSI_ACT_PUSH) | B(OSI_ACT_TWIST_CW), 0, 0,
           "the shoulder holds the twist when the stick lets go of it: the sources are separate");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, 0);
    expect(s, 0, 0, 0, "centred");

    /* with the right stick off it does nothing, and takes effect at once */
    osisession_set_right_stick(s, 0);
    check(osisession_get_int(s, "right_stick", 1) == 0, "the setting is kept");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 30000);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, -30000);
    sleep_ms(300);
    expect(s, 0, 0, 0, "right_stick off: the right stick holds nothing");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, -30000);
    expect(s, B(OSI_ACT_LEFT), 0, 0, "while the left stick still tilts the stick");
    osisession_set_right_stick(s, 1);
    expect(s, B(OSI_ACT_LEFT) | B(OSI_ACT_TWIST_CW) | B(OSI_ACT_PULL), 0, 0, "switched back on, the right stick (still held) works the knob");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTX, 0);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, 0);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTY, 0);
    expect(s, 0, 0, 0, "all centred");

    /* the console's buttons on the pad, and a button rebound to TIME and to RESET */
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_NORTH, true);
    check(osisession_binding_get(s, OSI_TARGET_KEY(OSI_KEY_HOLD)).button == OSI_PAD_BTN_NORTH, "North is HOLD by default");
    for (i = 0; i < 100 && !osisession_key_held(s, OSI_KEY_HOLD); i++) sleep_ms(20);
    check(osisession_key_held(s, OSI_KEY_HOLD) && !osisession_key_held(s, OSI_KEY_TIME), "and North holds HOLD, not TIME");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_NORTH, false);
    for (i = 0; i < 100 && osisession_key_held(s, OSI_KEY_HOLD); i++) sleep_ms(20);
    check(!osisession_key_held(s, OSI_KEY_HOLD), "released");

    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_WEST, true);
    expect(s, 0, 1, 0, "West holds TIME");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_WEST, false);
    expect(s, 0, 0, 0, "released");
    osisession_binding_set_button(s, OSI_TARGET_KEY(OSI_KEY_TIME), OSI_PAD_BTN_EAST, NULL, 0);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_EAST, true);
    expect(s, 0, 1, 0, "East, rebound to TIME, holds it and no longer pulls");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_EAST, false);
    expect(s, 0, 0, 0, "released");
    osisession_binding_set_button(s, OSI_TARGET_SWITCH(OSI_SW_RESET), OSI_PAD_BTN_START, NULL, 0);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_START, true);
    expect(s, 0, 0, 1, "Start, bound to RESET, holds it");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_START, false);
    expect(s, 0, 0, 0, "released");

    /* a D-pad direction rebound elsewhere stops steering */
    osisession_binding_set_button(s, OSI_TARGET_KEY(OSI_KEY_TIME), OSI_PAD_BTN_DPAD_UP, NULL, 0);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_UP, true);
    expect(s, 0, 1, 0, "D-pad up, bound to TIME, is TIME and not forward any more");
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_UP, false);
    expect(s, 0, 0, 0, "released");
    osisession_bindings_reset(s);

    /* A trigger past half travel once risked the gamepad thread taking its
     * own lock twice; a hang here is a ctest timeout. */
    osisession_binding_set_button(s, OSI_TARGET_KEY(OSI_KEY_TIME), OSI_PAD_BTN_LEFT_TRIGGER, NULL, 0);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767);
    expect(s, 0, 1, 0, "left trigger presses its binding");
    (void)osisession_gamepad_generation(s);
    (void)osisession_gamepad_effective_port(s, 0);
    check(1, "session lock still free with a trigger held");
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0);
    expect(s, 0, 0, 0, "left trigger released");
    osisession_gamepad_capture_begin(s);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
    {
        int btn = -1, got = 0, n;
        for (n = 0; n < 100 && !got; n++) {
            got = osisession_gamepad_capture_poll(s, &btn);
            if (!got) sleep_ms(20);
        }
        check(got && btn == OSI_PAD_BTN_RIGHT_TRIGGER, "map mode captures a trigger");
    }
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0);
    osisession_bindings_reset(s);

    /* hot-unplug while held: the stick, the knob, a button and RESET are
     * released, not left holding forever */
    osisession_binding_set_button(s, OSI_TARGET_KEY(OSI_KEY_TIME), OSI_PAD_BTN_EAST, NULL, 0);
    osisession_binding_set_button(s, OSI_TARGET_SWITCH(OSI_SW_RESET), OSI_PAD_BTN_START, NULL, 0);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_SOUTH, true);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_EAST, true);
    SDL_SetJoystickVirtualButton(vj, SDL_GAMEPAD_BUTTON_START, true);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_LEFTY, -30000);
    SDL_SetJoystickVirtualAxis(vj, SDL_GAMEPAD_AXIS_RIGHTX, -30000);
    expect(s, B(OSI_ACT_RIGHT) | B(OSI_ACT_PUSH) | B(OSI_ACT_FORWARD) | B(OSI_ACT_TWIST_CCW), 1, 1,
           "held before the unplug");
    SDL_CloseJoystick(vj);
    SDL_DetachVirtualJoystick(vid);
    for (i = 0; i < 100 && osisession_gamepad_count(s) != baseline; i++)
        sleep_ms(20);
    if (osisession_gamepad_count(s) == baseline)
        printf("ok: the unplugged pad is gone\n");
    else {
        printf("FAIL: the backend kept the detached pad (%d, baseline %d)\n",
               osisession_gamepad_count(s), baseline);
        failures++;
    }
    expect(s, 0, 0, 0, "and its contacts, button and RESET are released");
    osisession_bindings_reset(s);

    osisession_stop(s);
    osisession_free(s);

    persistence(&p);
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
