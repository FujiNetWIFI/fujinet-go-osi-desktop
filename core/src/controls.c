/*
 * controls.c -- the Controllers window's layout, the same for every toolkit
 * (osisession.h): the C1P's keyboard as the user's photo of their machine has
 * it, and the two joysticks the 600 board wires into the matrix.
 *
 * Units: 1.0 is the pitch of one key. The keyboard sits on the putty deck
 * under the aluminium CHALLENGER 1P nameplate, five rows staggered as on the
 * case:
 *
 *   !1 "2 #3 $4 %5 &6 '7 (8 )9 0 *: =- RUB OUT
 *   ESC Q W E R T Y U I O P LINE FEED RETURN
 *   CTRL A S D F G H J K L +; SHIFT LOCK REPEAT     BREAK
 *   SHIFT Z X C V B N M <, >. ?/ SHIFT
 *          [            space            ]
 *
 * Below the deck, each joystick is four arrows round its stick (drag from the
 * middle for the diagonals) and a fire button.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>

#include "osisession.h"

#define PI_F 3.14159265f
#define MAX_CONTROLS 96
#define KEY 0.92f                 /* a key's face; the rest of the pitch is gap */

static osi_control g_layout[MAX_CONTROLS];
static int g_n;
static float g_w, g_h;
static int g_built;

static void add(int kind, const char *label, const char *legend, int port, int target,
                unsigned mask, float x, float y, float w, float h)
{
    osi_control *c = &g_layout[g_n++];
    c->kind = kind;
    c->label = label;
    c->legend = legend;
    c->port = port;
    c->target = target;
    c->act_mask = mask;
    c->x = x;
    c->y = y;
    c->w = w;
    c->h = h;
}

static void key(int row, int col, float x, float y, float w)
{
    const int t = OSI_TARGET_KEY(row, col);
    const char *name = osi_key_name(row, col);
    const char *label = name;
    /* the space bar is blank; SHIFT is SHIFT on both sides */
    if (row == 1 && col == 4)
        label = "";
    else if (row == 0 && (col == 1 || col == 2))
        label = "SHIFT";
    add(row == 0 && col == 0 ? OSI_CTL_LATCH : OSI_CTL_KEY, label, osi_key_shifted(row, col), -1,
        t, 0, x, y, w * KEY + (w - 1.0f) * (1.0f - KEY), KEY);
}

static void joystick(int port, float x, float y)
{
    static const char *const caption[OSI_PLAYERS] = {"Joystick 1", "Joystick 2"};
    add(OSI_CTL_CAPTION, caption[port], NULL, port, -1, 0, x, y, 4.0f, 0.6f);
    /* the stick's base: a drag from its middle picks the direction */
    add(OSI_CTL_STICK, "", NULL, port, -1, 0, x + 0.4f, y + 0.8f, 3.0f, 3.0f);
    add(OSI_CTL_JOY_DIR, "▲", NULL, port, OSI_TARGET_JOY(port, OSI_JOY_UP),
        1u << OSI_JOY_UP, x + 1.45f, y + 0.85f, 0.9f, 0.85f);
    add(OSI_CTL_JOY_DIR, "▼", NULL, port, OSI_TARGET_JOY(port, OSI_JOY_DOWN),
        1u << OSI_JOY_DOWN, x + 1.45f, y + 2.9f, 0.9f, 0.85f);
    add(OSI_CTL_JOY_DIR, "◀", NULL, port, OSI_TARGET_JOY(port, OSI_JOY_LEFT),
        1u << OSI_JOY_LEFT, x + 0.45f, y + 1.875f, 0.85f, 0.9f);
    add(OSI_CTL_JOY_DIR, "▶", NULL, port, OSI_TARGET_JOY(port, OSI_JOY_RIGHT),
        1u << OSI_JOY_RIGHT, x + 2.5f, y + 1.875f, 0.85f, 0.9f);
    add(OSI_CTL_JOY_FIRE, "FIRE", NULL, port, OSI_TARGET_JOY(port, OSI_JOY_FIRE),
        1u << OSI_JOY_FIRE, x + 4.0f, y + 1.6f, 1.4f, 1.4f);
}

static void build(void)
{
    const float left = 0.6f, top = 2.2f;
    g_n = 0;

    add(OSI_CTL_DECK, "", NULL, -1, -1, 0, 0.0f, 0.0f, 16.2f, 7.9f);
    add(OSI_CTL_PLATE, "CHALLENGER   1P", NULL, -1, -1, 0, 1.0f, 0.4f, 9.6f, 1.1f);

    /* row 1: the digits, : - and RUB OUT */
    {
        static const int8_t r1[13][2] = {{7, 7}, {7, 6}, {7, 5}, {7, 4}, {7, 3}, {7, 2}, {7, 1},
                                         {6, 7}, {6, 6}, {6, 5}, {6, 4}, {6, 3}, {6, 2}};
        for (int i = 0; i < 13; i++)
            key(r1[i][0], r1[i][1], left + 1.25f + (float)i, top, 1.0f);
    }
    /* row 2: ESC, Q-P, LINE FEED, RETURN */
    {
        static const int8_t r2[12][2] = {{0, 5}, {1, 7}, {4, 7}, {4, 6}, {4, 5}, {4, 4},
                                         {4, 3}, {4, 2}, {4, 1}, {5, 5}, {1, 1}, {5, 4}};
        for (int i = 0; i < 12; i++)
            key(r2[i][0], r2[i][1], left + 0.5f + (float)i, top + 1.0f, 1.0f);
        key(5, 3, left + 12.5f, top + 1.0f, 1.5f);
    }
    /* row 3: CTRL, A-L, ;, SHIFT LOCK, REPEAT, and BREAK set apart */
    {
        static const int8_t r3[13][2] = {{0, 6}, {1, 6}, {3, 7}, {3, 6}, {3, 5}, {3, 4}, {3, 3},
                                         {3, 2}, {3, 1}, {5, 6}, {1, 2}, {0, 0}, {0, 7}};
        for (int i = 0; i < 13; i++)
            key(r3[i][0], r3[i][1], left + 0.25f + (float)i, top + 2.0f, 1.0f);
        add(OSI_CTL_BREAK, "BREAK", NULL, -1, OSI_TARGET_BREAK, 0, left + 13.75f, top + 2.0f,
            KEY, KEY);
    }
    /* row 4: SHIFT, Z-M, , . /, SHIFT */
    {
        static const int8_t r4[10][2] = {{1, 5}, {2, 7}, {2, 6}, {2, 5}, {2, 4},
                                         {2, 3}, {2, 2}, {2, 1}, {5, 7}, {1, 3}};
        key(0, 2, left, top + 3.0f, 1.5f);
        for (int i = 0; i < 10; i++)
            key(r4[i][0], r4[i][1], left + 1.5f + (float)i, top + 3.0f, 1.0f);
        key(0, 1, left + 11.5f, top + 3.0f, 1.5f);
    }
    /* the space bar */
    key(1, 4, left + 2.5f, top + 4.0f, 8.5f);

    joystick(0, 0.6f, 8.4f);
    joystick(1, 8.8f, 8.4f);

    g_w = 16.2f;
    g_h = 12.4f;
    g_built = 1;
}

static void ensure_built(void)
{
    if (!g_built)
        build();
}

const osi_control *osisession_controls_layout(int machine, int *n, float *width, float *height)
{
    (void)machine;
    ensure_built();
    if (n)
        *n = g_n;
    if (width)
        *width = g_w;
    if (height)
        *height = g_h;
    return g_layout;
}

int osisession_controls_hit(int machine, float x, float y)
{
    (void)machine;
    ensure_built();
    /* topmost first: the arrows sit on their stick, the keys on the deck */
    for (int i = g_n - 1; i >= 0; i--)
    {
        const osi_control *c = &g_layout[i];
        if (c->kind == OSI_CTL_DECK || c->kind == OSI_CTL_PLATE || c->kind == OSI_CTL_CAPTION)
            continue;
        if (c->kind == OSI_CTL_STICK)
        {
            const float r = c->w / 2, dx = x - (c->x + r), dy = y - (c->y + r);
            if (dx * dx + dy * dy <= r * r)
                return i;
            continue;
        }
        if (x >= c->x && x < c->x + c->w && y >= c->y && y < c->y + c->h)
            return i;
    }
    return -1;
}

unsigned osisession_stick_from_vector(float dx, float dy, float radius)
{
    static const unsigned sector[8] = {
        1u << OSI_JOY_RIGHT,
        (1u << OSI_JOY_RIGHT) | (1u << OSI_JOY_UP),
        1u << OSI_JOY_UP,
        (1u << OSI_JOY_LEFT) | (1u << OSI_JOY_UP),
        1u << OSI_JOY_LEFT,
        (1u << OSI_JOY_LEFT) | (1u << OSI_JOY_DOWN),
        1u << OSI_JOY_DOWN,
        (1u << OSI_JOY_RIGHT) | (1u << OSI_JOY_DOWN),
    };
    if (radius <= 0.0f || sqrtf(dx * dx + dy * dy) < radius * 0.25f)
        return 0;
    float deg = atan2f(-dy, dx) * 180.0f / PI_F;
    if (deg < 0)
        deg += 360.0f;
    return sector[(int)floorf((deg + 22.5f) / 45.0f) & 7];
}
