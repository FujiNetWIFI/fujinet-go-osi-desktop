/*
 * The Win32 Controllers window (F9): the Challenger 1P's keyboard drawn as a
 * player sees it -- the putty deck, the CHALLENGER 1P nameplate, 53 black keys
 * with white legends and the SHIFT LOCK lamp, with both joysticks under it --
 * from the session's layout (osisession_controls_layout, in layout units, one
 * key pitch each), so every frontend shows the same keyboard. Then the
 * gamepads with their assignments and Map mode.
 *
 * Mouse: a press on a key, SHIFT LOCK, BREAK, a joystick arrow or fire button
 * holds that target (osisession_pointer_press) until the button is let go --
 * the raw button-down and button-up, never a click: the machine scans its
 * keyboard once per frame, so a press present only for the instant of a click
 * falls between scans. A drag from a joystick base tilts it eight ways
 * (osisession_pointer_joy with osisession_stick_from_vector). The mouse is
 * captured on press; letting go anywhere, losing the capture, hiding or
 * deactivating the window releases whatever the pointer holds.
 *
 * What the machine sees held -- keyboard, gamepads and this window together
 * (osisession_target_held) -- is polled every 40 ms and painted in the accent,
 * so the window doubles as a keyboard and gamepad tester.
 *
 * FIXED SIZE: laid out once for the keyboard, three gamepad rows and the Map
 * row, in a caption-only tool window with no thick frame and no maximize
 * box, so neither Map mode nor a long gamepad name changes its size.
 *
 * MAP MODE: Map arms a two-step rebind -- click a part to pick the target
 * (the two session actions below the keyboard too), then press a host key OR
 * a gamepad button (Esc cancels). While armed the parts show what drives
 * them, typing does not reach the machine, and rebinding steals the key from
 * whatever held it. "Show bindings" shows the same legends outside Map mode.
 *
 * The art is drawn at twice the size into a memory bitmap and shrunk with
 * HALFTONE (GDI has no anti-aliasing of its own); the text goes on after at
 * the window's own size.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include "controllers_window.h"

/* GET_X_LPARAM / GET_Y_LPARAM live here, not in windows.h. */
#include <windowsx.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../help/help_window.h"
#include "../key_forward.h"
#include "../win_common.h"

#define PANEL_CLASS   "FujiNetGoOsiControllers"
#define PANEL_STYLE   (WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN)
#define PANEL_EXSTYLE WS_EX_TOOLWINDOW

/* Sizes at 96 dpi; S() scales them to the window's. */
#define U96         38      /* pixels per layout unit (a key pitch) */
#define MARGIN      12
#define HEAD_H      22
#define ROW_H       26      /* one gamepad's row */
#define PAD_ROWS     3      /* gamepad rows the window has room for */
#define SEG_W       64      /* Automatic / Player 1 / Player 2 */
#define BTN_H       28
#define MAP_W       60
#define DEFAULTS_W  76
#define SHOW_W     124
#define ACT_W      104
#define HELP_W      64

#define IDT_CAPTURE 1
#define IDT_HELD    2
#define IDT_PADS    3

#define PI_D 3.14159265358979323846

/* The strip's buttons (everything below the keyboard that is pressed). */
enum { SB_MAP, SB_DEFAULTS, SB_SHOW, SB_ACT_POWER, SB_ACT_STOP, SB_HELP, SB_COUNT };

typedef struct {
    unsigned generation;
    int count, assign[PAD_ROWS], effective[PAD_ROWS];
} pads_state;

static HWND g_panel, g_parent;
static osisession *g_session;
static int g_dpi = 96;

/* Map mode: -2 idle, -1 armed and waiting for a target, >= 0 waiting for a
 * key or pad button to bind to that target. */
static int g_map_state = -2;
static int g_show_bindings;
static WPARAM g_swallow_vk;     /* the key Map took: its repeats and release too */
static char g_hint[300];

/* The layout (units), and where it sits in the client. */
static const osi_control *g_layout;
static int g_nlayout;
static float g_lw, g_lh;
static int g_built_machine = -1;
static double g_u, g_ox, g_oy;
static struct { double cx, cy, r; } g_disc[OSI_PLAYERS];      /* per joystick */

/* What the pointer holds. */
static int g_mouse_part = -1;       /* a pressed key-like part (layout index) */
static int g_mouse_port = -1;       /* a stick drag */
static int g_mouse_action = -1;     /* a pressed session action button */
static unsigned g_stick_mask[OSI_PLAYERS];  /* the bits last given to osisession_pointer_joy */

/* What was last painted as held, by target. */
static unsigned char g_shown[OSI_TARGET_COUNT];

static pads_state g_pads_shown;
static int g_total_w, g_total_h;
static RECT g_case_rc, g_gp_rc, g_gp_head_rc, g_gp_row_rc[PAD_ROWS];
static RECT g_btn_rc[SB_COUNT], g_hint_rc;

static HBRUSH g_accent_brush;
static HFONT g_font, g_bold, g_key, g_legend, g_small, g_micro, g_tiny, g_plate;

static void refresh_held(void);
static void osi_controllers_binding_label(int target, char *out, int outsz);

static int S(int v) { return osi_scale(v, g_dpi); }

/* ---- fonts ------------------------------------------------------------------ */

static void free_fonts(void)
{
    HFONT *f[] = { &g_font, &g_bold, &g_key, &g_legend, &g_small, &g_micro, &g_tiny, &g_plate };
    size_t i;
    for (i = 0; i < sizeof f / sizeof f[0]; i++)
        if (*f[i]) { DeleteObject(*f[i]); *f[i] = NULL; }
}

/* The nameplate's heavy block letters. */
static HFONT make_plate_font(int dpi)
{
    LOGFONTA lf;
    memset(&lf, 0, sizeof lf);
    lf.lfHeight = -MulDiv(21, dpi, 96);
    lf.lfWeight = FW_HEAVY;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = ANTIALIASED_QUALITY;
    snprintf(lf.lfFaceName, sizeof lf.lfFaceName, "%s", "Arial Black");
    return CreateFontIndirectA(&lf);
}

static void make_fonts(void)
{
    free_fonts();
    g_font = osi_make_font(g_dpi, 0, FW_NORMAL, NULL);
    g_bold = osi_make_font(g_dpi, 0, FW_BOLD, NULL);
    g_key = osi_make_font(g_dpi, 15, FW_BOLD, NULL);        /* a key's own label */
    g_legend = osi_make_font(g_dpi, 11, FW_BOLD, NULL);     /* the shifted legend over it */
    g_small = osi_make_font(g_dpi, 9, FW_BOLD, NULL);       /* two-line labels */
    g_micro = osi_make_font(g_dpi, 8, FW_BOLD, NULL);       /* REPEAT */
    g_tiny = osi_make_font(g_dpi, 10, FW_NORMAL, NULL);     /* Map legends */
    g_plate = make_plate_font(g_dpi);
}

/* ---- text -------------------------------------------------------------------- */

/* UTF-8 (legends, key names, gamepad names) through DrawTextW. */
static int text_out(HDC dc, const char *utf8, RECT *rc, UINT fmt)
{
    wchar_t w[256];
    if (!utf8 || !*utf8) return 0;
    if (MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, (int)(sizeof w / sizeof w[0])) <= 0) return 0;
    return DrawTextW(dc, w, -1, rc, fmt | DT_NOPREFIX);
}

static void text_line(HDC dc, const char *utf8, const RECT *rc, UINT fmt)
{
    RECT r = *rc;
    text_out(dc, utf8, &r, fmt | DT_SINGLELINE | DT_VCENTER);
}

/* Centred both ways, wrapped (a Map legend is a key and a pad button). */
static void text_block(HDC dc, const char *utf8, const RECT *rc)
{
    RECT m = *rc;
    int h;
    InflateRect(&m, -S(1), 0);
    h = text_out(dc, utf8, &m, DT_CENTER | DT_WORDBREAK | DT_CALCRECT);
    m.left = rc->left + S(1);
    m.right = rc->right - S(1);
    m.top = rc->top + ((rc->bottom - rc->top) - h) / 2;
    if (m.top < rc->top) m.top = rc->top;
    m.bottom = rc->bottom;
    text_out(dc, utf8, &m, DT_CENTER | DT_WORDBREAK);
}

static COLORREF rgb_of(unsigned v)
{
    return RGB((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
}

#define C_ACCENT   rgb_of(OSISESSION_ACCENT_RGB)
#define C_ACCENT_D rgb_of(OSISESSION_ACCENT_DARK_RGB)
#define C_ON_ACC   RGB(0x14, 0x14, 0x14)         /* dark text on the accent */
#define C_DECK     rgb_of(OSI_SKIN_DECK_RGB)
#define C_DECK_D   rgb_of(OSI_SKIN_DECK_DARK)
#define C_KEY      rgb_of(OSI_SKIN_KEY_RGB)
#define C_LEGEND   rgb_of(OSI_SKIN_LEGEND_RGB)
#define C_PLATE    rgb_of(OSI_SKIN_PLATE_RGB)
#define C_PLATE_T  rgb_of(OSI_SKIN_PLATE_TEXT)

/* ---- art: GDI at a supersampled scale ------------------------------------------- */

/* One art pass draws the client rectangle with its top-left at (g_art_x,
 * g_art_y) into a bitmap g_art_k times the size. */
static int g_art_k = 1, g_art_x, g_art_y;

static int AX(double v) { return (int)floor((v - g_art_x) * g_art_k + 0.5); }
static int AY(double v) { return (int)floor((v - g_art_y) * g_art_k + 0.5); }
static int AL(double v) { return (int)floor(v * g_art_k + 0.5); }

static void poly(HDC dc, const POINT *pt, int n, COLORREF fill, COLORREF line, double lw)
{
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, lw > 0 ? AL(lw) : 0, line);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, lw > 0 ? (HGDIOBJ)p : GetStockObject(NULL_PEN));
    Polygon(dc, pt, n);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(p);
    DeleteObject(b);
}

static void ellipse(HDC dc, double cx, double cy, double rx, double ry, COLORREF fill, COLORREF line, double lw)
{
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, lw > 0 ? AL(lw) : 0, line);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, lw > 0 ? (HGDIOBJ)p : GetStockObject(NULL_PEN));
    Ellipse(dc, AX(cx - rx), AY(cy - ry), AX(cx + rx), AY(cy + ry));
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(p);
    DeleteObject(b);
}

static void rrect(HDC dc, double x, double y, double w, double h, double rad, COLORREF fill, COLORREF line,
                  double lw)
{
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, lw > 0 ? AL(lw) : 0, line);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, lw > 0 ? (HGDIOBJ)p : GetStockObject(NULL_PEN));
    RoundRect(dc, AX(x), AY(y), AX(x + w), AY(y + h), AL(rad * 2), AL(rad * 2));
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(p);
    DeleteObject(b);
}

/* The pixel rectangle of a layout part. */
static void part_box(const osi_control *c, double *x, double *y, double *w, double *h)
{
    *x = g_ox + (double)c->x * g_u;
    *y = g_oy + (double)c->y * g_u;
    *w = (double)c->w * g_u;
    *h = (double)c->h * g_u;
}

static void part_rect(const osi_control *c, RECT *r)
{
    double x, y, w, h;
    part_box(c, &x, &y, &w, &h);
    SetRect(r, (int)floor(x), (int)floor(y), (int)ceil(x + w), (int)ceil(y + h));
}

static int binding_mode(void)
{
    return g_map_state != -2 || g_show_bindings;
}

/* Whether a part is shown held: what the machine sees, in the accent. In Map
 * mode the armed target is the one lit. */
static int part_lit(const osi_control *c)
{
    if (c->target < 0) return 0;
    if (g_map_state != -2) return g_map_state >= 0 && c->target == g_map_state;
    return g_shown[c->target] != 0;
}

/* A colour a fraction of the way from a to b. */
static COLORREF mix(COLORREF a, COLORREF b, int pct)
{
    return RGB(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * pct / 100,
               GetGValue(a) + (GetGValue(b) - GetGValue(a)) * pct / 100,
               GetBValue(a) + (GetBValue(b) - GetBValue(a)) * pct / 100);
}

/* A filled triangle (the joystick arrows). */
static void tri(HDC dc, double cx, double cy, double hw, double hh, int dir, COLORREF col)
{
    POINT pt[3];
    /* dir: 0 up, 1 down, 2 left, 3 right */
    switch (dir) {
    case 0: pt[0].x = AX(cx); pt[0].y = AY(cy - hh); pt[1].x = AX(cx + hw); pt[1].y = AY(cy + hh);
            pt[2].x = AX(cx - hw); pt[2].y = pt[1].y; break;
    case 1: pt[0].x = AX(cx); pt[0].y = AY(cy + hh); pt[1].x = AX(cx + hw); pt[1].y = AY(cy - hh);
            pt[2].x = AX(cx - hw); pt[2].y = pt[1].y; break;
    case 2: pt[0].x = AX(cx - hh); pt[0].y = AY(cy); pt[1].x = AX(cx + hh); pt[1].y = AY(cy + hw);
            pt[2].x = pt[1].x; pt[2].y = AY(cy - hw); break;
    default: pt[0].x = AX(cx + hh); pt[0].y = AY(cy); pt[1].x = AX(cx - hh); pt[1].y = AY(cy + hw);
            pt[2].x = pt[1].x; pt[2].y = AY(cy - hw); break;
    }
    poly(dc, pt, 3, col, col, 0.5);
}

/* The deck: putty with a darker shaded edge and a lit top. */
static void art_deck(HDC dc, const osi_control *c)
{
    double x, y, w, h;
    part_box(c, &x, &y, &w, &h);
    rrect(dc, x, y, w, h, g_u * 0.35, C_DECK_D, mix(C_DECK_D, RGB(0, 0, 0), 35), 1.0);
    rrect(dc, x + g_u * 0.1, y + g_u * 0.06, w - g_u * 0.2, h - g_u * 0.2, g_u * 0.3, C_DECK, C_DECK, 0);
}

/* The nameplate: brushed aluminium, a gentle gradient in bands, a hairline edge. */
static void art_plate(HDC dc, const osi_control *c)
{
    double x, y, w, h;
    int i;
    const int bands = 14;
    part_box(c, &x, &y, &w, &h);
    rrect(dc, x, y, w, h, g_u * 0.12, mix(C_PLATE, RGB(0, 0, 0), 45), mix(C_PLATE, RGB(0, 0, 0), 45), 1.0);
    for (i = 0; i < bands; i++) {
        const double by = y + g_u * 0.04 + (h - g_u * 0.08) * i / bands;
        const int pct = i * 100 / bands;
        const COLORREF col = pct < 40 ? mix(mix(C_PLATE, RGB(255, 255, 255), 35), C_PLATE, pct * 100 / 40)
                                      : mix(C_PLATE, mix(C_PLATE, RGB(0, 0, 0), 22), (pct - 40) * 100 / 60);
        RECT r;
        HBRUSH b = CreateSolidBrush(col);
        r.left = AX(x + g_u * 0.04);
        r.right = AX(x + w - g_u * 0.04);
        r.top = AY(by);
        r.bottom = AY(by + (h - g_u * 0.08) / bands) + 1;
        FillRect(dc, &r, b);
        DeleteObject(b);
    }
}

/* One key: a black rounded cap with a slightly lighter top face; lit in the
 * accent while held. */
static void art_key(HDC dc, const osi_control *c)
{
    double x, y, w, h;
    const int latch = c->kind == OSI_CTL_LATCH;
    /* SHIFT LOCK shows its state as a pressed key and its lamp, never the accent */
    const int lit = latch && g_map_state == -2 ? 0 : part_lit(c);
    const int down = latch && g_shown[c->target];
    const double pad = g_u * 0.04;
    part_box(c, &x, &y, &w, &h);
    if (down) y += g_u * 0.05;
    rrect(dc, x + pad, y + pad, w - 2 * pad, h - 2 * pad, g_u * 0.14, lit ? C_ACCENT_D : mix(C_KEY, RGB(0, 0, 0), 40),
          mix(C_DECK_D, RGB(0, 0, 0), 55), 1.0);
    rrect(dc, x + pad + g_u * 0.05, y + pad + g_u * 0.03, w - 2 * pad - g_u * 0.1, h - 2 * pad - g_u * 0.12,
          g_u * 0.12, lit ? C_ACCENT : (down ? mix(C_KEY, RGB(255, 255, 255), 4) : mix(C_KEY, RGB(255, 255, 255), 11)),
          lit ? C_ACCENT : C_KEY, 0);
    if (latch) {
        /* the SHIFT LOCK lamp, small and lit while latched */
        const double lx = x + w - g_u * 0.2, ly = y + g_u * 0.2;
        ellipse(dc, lx, ly, g_u * 0.09, g_u * 0.09, g_shown[c->target] ? RGB(0xff, 0x4a, 0x3c) : RGB(0x4a, 0x14, 0x12),
                RGB(0x20, 0x08, 0x08), 0.6);
    }
}

/* A joystick base with its nub, moved toward the held direction. */
static void art_stick(HDC dc, const osi_control *c)
{
    const int port = c->port;
    const double cx = g_disc[port].cx, cy = g_disc[port].cy, r = g_disc[port].r;
    double dx = (int)(g_shown[OSI_TARGET_JOY(port, OSI_JOY_RIGHT)] != 0) - (int)(g_shown[OSI_TARGET_JOY(port, OSI_JOY_LEFT)] != 0);
    double dy = (int)(g_shown[OSI_TARGET_JOY(port, OSI_JOY_DOWN)] != 0) - (int)(g_shown[OSI_TARGET_JOY(port, OSI_JOY_UP)] != 0);
    const double len = sqrt(dx * dx + dy * dy);
    if (len > 0) { dx /= len; dy /= len; }
    ellipse(dc, cx, cy, r, r, RGB(0x1c, 0x1b, 0x20), RGB(0x08, 0x08, 0x0a), 1.5);
    ellipse(dc, cx, cy, r * 0.82, r * 0.82, RGB(0x2a, 0x29, 0x30), RGB(0x14, 0x14, 0x18), 1.0);
    ellipse(dc, cx + dx * r * 0.18, cy + dy * r * 0.18, r * 0.34, r * 0.34, len > 0 ? C_ACCENT_D : RGB(0x0e, 0x0d, 0x12),
            len > 0 ? C_ACCENT : RGB(0x50, 0x50, 0x58), 1.0);
    ellipse(dc, cx + dx * r * 0.18 - r * 0.07, cy + dy * r * 0.18 - r * 0.09, r * 0.13, r * 0.13,
            len > 0 ? C_ACCENT : RGB(0x4a, 0x4a, 0x52), RGB(0x4a, 0x4a, 0x52), 0);
}

static void art_joy_dir(HDC dc, const osi_control *c)
{
    double x, y, w, h;
    const int lit = part_lit(c);
    int dir = 0;
    part_box(c, &x, &y, &w, &h);
    if (c->act_mask == (1u << OSI_JOY_DOWN)) dir = 1;
    else if (c->act_mask == (1u << OSI_JOY_LEFT)) dir = 2;
    else if (c->act_mask == (1u << OSI_JOY_RIGHT)) dir = 3;
    rrect(dc, x, y, w, h, g_u * 0.14, lit ? C_ACCENT : RGB(0x3a, 0x39, 0x40), lit ? C_ACCENT_D : RGB(0x64, 0x63, 0x6c), 1.0);
    if (!(binding_mode() && c->target >= 0))
        tri(dc, x + w / 2, y + h / 2, w * 0.24, h * 0.17, dir, lit ? C_ON_ACC : RGB(0xe8, 0xe8, 0xe8));
}

static void art_fire(HDC dc, const osi_control *c)
{
    double x, y, w, h;
    const int lit = part_lit(c);
    part_box(c, &x, &y, &w, &h);
    ellipse(dc, x + w / 2, y + h / 2, w / 2, h / 2, lit ? C_ACCENT_D : RGB(0x6c, 0x10, 0x0c), RGB(0x2a, 0x06, 0x04), 1.2);
    ellipse(dc, x + w / 2, y + h / 2 - h * 0.03, w * 0.42, h * 0.42, lit ? C_ACCENT : RGB(0xc4, 0x1f, 0x16),
            lit ? C_ACCENT : RGB(0xc4, 0x1f, 0x16), 0);
    ellipse(dc, x + w * 0.42, y + h * 0.36, w * 0.14, h * 0.1, lit ? mix(C_ACCENT, RGB(255, 255, 255), 50) : RGB(0xee, 0x6a, 0x5a),
            RGB(0xee, 0x6a, 0x5a), 0);
}

/* The keyboard and the joysticks, supersampled. */
static void art_all(HDC dc)
{
    int i;
    for (i = 0; i < g_nlayout; i++) {
        const osi_control *c = &g_layout[i];
        if (c->kind == OSI_CTL_DECK) art_deck(dc, c);
    }
    for (i = 0; i < g_nlayout; i++) {
        const osi_control *c = &g_layout[i];
        switch (c->kind) {
        case OSI_CTL_PLATE: art_plate(dc, c); break;
        case OSI_CTL_KEY: case OSI_CTL_LATCH: case OSI_CTL_BREAK: art_key(dc, c); break;
        case OSI_CTL_STICK: art_stick(dc, c); break;
        case OSI_CTL_JOY_DIR: art_joy_dir(dc, c); break;
        case OSI_CTL_JOY_FIRE: art_fire(dc, c); break;
        default: break;
        }
    }
}

/* Text over a key: the shifted legend small above its label, a two-word label
 * on two lines. In Map mode (or Show bindings) the key shows what drives it. */
static void text_key(HDC dc, const osi_control *c, const RECT *r)
{
    const int lit = c->kind == OSI_CTL_LATCH && g_map_state == -2 ? 0 : part_lit(c);
    const COLORREF fg = lit ? C_ON_ACC : C_LEGEND;
    char legend[96];
    RECT cap = *r;
    InflateRect(&cap, -S(2), -S(3));
    if (binding_mode() && c->target >= 0) {
        osi_controllers_binding_label(c->target, legend, sizeof legend);
        SelectObject(dc, g_tiny);
        SetTextColor(dc, fg);
        text_block(dc, legend, &cap);
        return;
    }
    if (!c->label || !c->label[0]) return;
    SetTextColor(dc, fg);
    if (strchr(c->label, ' ')) {
        /* RUB OUT, LINE FEED, SHIFT LOCK: two lines, small */
        char a[32], b[32];
        const char *sp = strchr(c->label, ' ');
        const size_t n = (size_t)(sp - c->label);
        RECT l1 = cap, l2 = cap;
        const int mid = (cap.top + cap.bottom) / 2;
        snprintf(a, sizeof a, "%.*s", (int)(n < sizeof a ? n : sizeof a - 1), c->label);
        snprintf(b, sizeof b, "%s", sp + 1);
        l1.bottom = mid;
        l2.top = mid;
        SelectObject(dc, g_small);
        text_line(dc, a, &l1, DT_CENTER);
        text_line(dc, b, &l2, DT_CENTER);
        return;
    }
    if (c->legend && c->legend[0]) {
        /* shifted legend above, label centred-low */
        RECT up = cap, low = cap;
        const int mid = (cap.top + cap.bottom) / 2;
        up.bottom = mid;
        low.top = mid - S(2);
        SelectObject(dc, g_legend);
        SetTextColor(dc, lit ? C_ON_ACC : mix(C_LEGEND, C_KEY, 25));
        text_line(dc, c->legend, &up, DT_CENTER);
        SelectObject(dc, g_key);
        SetTextColor(dc, fg);
        text_line(dc, c->label, &low, DT_CENTER);
    } else if (strlen(c->label) > 5) {
        SelectObject(dc, g_micro);
        text_line(dc, c->label, &cap, DT_CENTER);
    } else if (strlen(c->label) > 3) {
        SelectObject(dc, g_small);
        text_line(dc, c->label, &cap, DT_CENTER);
    } else {
        SelectObject(dc, g_key);
        text_line(dc, c->label, &cap, DT_CENTER);
    }
}

/* The labels over the art, at the window's own size. */
static void text_parts(HDC dc)
{
    int i;
    SetBkMode(dc, TRANSPARENT);
    for (i = 0; i < g_nlayout; i++) {
        const osi_control *c = &g_layout[i];
        RECT r;
        part_rect(c, &r);
        switch (c->kind) {
        case OSI_CTL_CAPTION:
            SelectObject(dc, g_bold);
            SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
            text_line(dc, c->label, &r, DT_LEFT);
            break;
        case OSI_CTL_PLATE: {
            /* "CHALLENGER   1P" in heavy block letters, spread across the plate */
            RECT t = r;
            SelectObject(dc, g_plate);
            SetTextColor(dc, C_PLATE_T);
            text_line(dc, c->label, &t, DT_CENTER);
            break;
        }
        case OSI_CTL_KEY: case OSI_CTL_LATCH: case OSI_CTL_BREAK:
            text_key(dc, c, &r);
            break;
        case OSI_CTL_JOY_FIRE:
            if (binding_mode() && c->target >= 0) {
                char legend[96];
                osi_controllers_binding_label(c->target, legend, sizeof legend);
                SelectObject(dc, g_tiny);
                SetTextColor(dc, C_ON_ACC);
                text_block(dc, legend, &r);
            } else {
                SelectObject(dc, g_small);
                SetTextColor(dc, part_lit(c) ? C_ON_ACC : C_LEGEND);
                text_line(dc, c->label, &r, DT_CENTER);
            }
            break;
        case OSI_CTL_JOY_DIR:
            if (binding_mode() && c->target >= 0) {
                char legend[96];
                osi_controllers_binding_label(c->target, legend, sizeof legend);
                SelectObject(dc, g_tiny);
                SetTextColor(dc, part_lit(c) ? C_ON_ACC : RGB(0xe8, 0xe8, 0xe8));
                text_block(dc, legend, &r);
            }
            break;
        default:
            break;
        }
    }
}

/* ---- the strip: gamepads, Map ------------------------------------------------------- */

static void draw_face(HDC dc, const RECT *rc, int pushed, int accent)
{
    RECT r = *rc;
    if (accent) {
        FillRect(dc, &r, g_accent_brush);
        FrameRect(dc, &r, (HBRUSH)GetStockObject(GRAY_BRUSH));
        SetTextColor(dc, C_ON_ACC);
    } else {
        DrawFrameControl(dc, &r, DFC_BUTTON, DFCS_BUTTONPUSH | (pushed ? DFCS_PUSHED : 0));
        SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
    }
}

/* In Map mode a target shows what drives it: the key, then the pad button. */
static void osi_controllers_binding_label(int target, char *out, int outsz)
{
    const osi_binding bind = osisession_binding_get(g_session, target);
    char key[32];
    key[0] = '\0';
    osisession_keysym_name(bind.keysym, key, sizeof key);
    if (bind.button != OSI_PAD_BTN_NONE)
        snprintf(out, (size_t)outsz, "%s\n%s", key[0] ? key : "\xe2\x80\x94", osi_pad_button_name(bind.button));
    else
        snprintf(out, (size_t)outsz, "%s", key[0] ? key : "\xe2\x80\x94");
}

static const char *strip_label(int b)
{
    switch (b) {
    case SB_MAP: return g_map_state == -2 ? "Map" : "Done";
    case SB_DEFAULTS: return "Defaults";
    case SB_SHOW: return "Show bindings";
    case SB_ACT_POWER: return "Power Cycle";
    case SB_ACT_STOP: return "Debugger Stop";
    default: return "Help";
    }
}

static int strip_target(int b)
{
    return b == SB_ACT_POWER ? OSI_TARGET_SYSACT(OSI_SYSACT_POWER_CYCLE)
         : b == SB_ACT_STOP ? OSI_TARGET_SYSACT(OSI_SYSACT_DEBUG_STOP) : -1;
}

static void segment_rect(int row, int seg, RECT *rc)
{
    const RECT *r = &g_gp_row_rc[row];
    const int x = r->right - (3 - seg) * (S(SEG_W) + S(4)) + S(4);
    SetRect(rc, x, r->top + 1, x + S(SEG_W), r->bottom - 1);
}

static void gp_name_rect(int row, RECT *rc)
{
    RECT seg0;
    segment_rect(row, 0, &seg0);
    *rc = g_gp_row_rc[row];
    rc->right = seg0.left - S(110);
}

/* One row per gamepad: its name, the player it drives now, and the Automatic /
 * Player 1 / Player 2 choice, the current one pushed in. */
static void paint_gamepads(HDC dc)
{
    static const char *const segs[3] = { "Automatic", "Player 1", "Player 2" };
    const int n = osisession_gamepad_count(g_session);
    int i, s;

    SelectObject(dc, g_bold);
    SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
    text_line(dc, "Gamepads", &g_gp_head_rc, DT_LEFT);
    SelectObject(dc, g_font);
    SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
    if (n == 0) {
        text_line(dc, "No gamepads connected", &g_gp_row_rc[0], DT_LEFT);
        return;
    }
    if (n > PAD_ROWS) {
        char more[48];
        snprintf(more, sizeof more, "%d more not shown", n - PAD_ROWS);
        text_line(dc, more, &g_gp_head_rc, DT_RIGHT);
    }
    for (i = 0; i < n && i < PAD_ROWS; i++) {
        const int assign = osisession_gamepad_assignment(g_session, i);
        const int eff = osisession_gamepad_effective_port(g_session, i);
        const int on = assign < 0 || assign >= 2 ? 0 : assign + 1;
        char name[128], line[32];
        RECT name_rc, eff_rc, seg0;

        gp_name_rect(i, &name_rc);
        segment_rect(i, 0, &seg0);
        osisession_gamepad_name(g_session, i, name, sizeof name);
        SelectObject(dc, g_font);
        SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
        text_line(dc, name, &name_rc, DT_LEFT | DT_END_ELLIPSIS);
        if (eff >= 0) snprintf(line, sizeof line, "drives player %d", eff + 1);
        else snprintf(line, sizeof line, "drives nothing");
        SetRect(&eff_rc, name_rc.right + S(8), name_rc.top, seg0.left - S(8), name_rc.bottom);
        SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        text_line(dc, line, &eff_rc, DT_RIGHT);
        for (s = 0; s < 3; s++) {
            RECT r;
            segment_rect(i, s, &r);
            draw_face(dc, &r, s == on, 0);
            text_line(dc, segs[s], &r, DT_CENTER);
        }
    }
}

static void paint_strip(HDC dc)
{
    int b;
    SelectObject(dc, g_font);
    for (b = 0; b < SB_COUNT; b++) {
        const int armed = (b == SB_MAP && g_map_state != -2) || (b == SB_SHOW && g_show_bindings) ||
                          (g_map_state >= 0 && strip_target(b) == g_map_state);
        draw_face(dc, &g_btn_rc[b], (b == g_mouse_action) || (b == SB_SHOW && g_show_bindings && 0), armed);
        text_line(dc, strip_label(b), &g_btn_rc[b], DT_CENTER);
    }
    SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
    text_line(dc, g_hint, &g_hint_rc, DT_LEFT | DT_END_ELLIPSIS);
}

/* The whole window: the keyboard's art supersampled, its text, the strip. Only
 * what the update region needs is drawn. */
static void paint_rect(HDC dc, const RECT *inv)
{
    RECT art;
    const int k = 2;
    HDC mem;
    HBITMAP bmp;
    void *bits = NULL;
    BITMAPINFO bmi;
    HGDIOBJ old;

    FillRect(dc, inv, GetSysColorBrush(COLOR_BTNFACE));
    SetBkMode(dc, TRANSPARENT);

    /* the art: the intersection with the keyboard area, at 2x */
    IntersectRect(&art, inv, &g_case_rc);
    if (!IsRectEmpty(&art)) {
        const int w = art.right - art.left, h = art.bottom - art.top;
        memset(&bmi, 0, sizeof bmi);
        bmi.bmiHeader.biSize = sizeof bmi.bmiHeader;
        bmi.bmiHeader.biWidth = w * k;
        bmi.bmiHeader.biHeight = -h * k;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        mem = CreateCompatibleDC(dc);
        bmp = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        if (bmp) {
            COLORREF face = GetSysColor(COLOR_BTNFACE);
            HBRUSH fb = CreateSolidBrush(face);
            RECT all = { 0, 0, w * k, h * k };
            old = SelectObject(mem, bmp);
            FillRect(mem, &all, fb);
            DeleteObject(fb);
            SetBkMode(mem, TRANSPARENT);
            g_art_k = k;
            g_art_x = art.left;
            g_art_y = art.top;
            art_all(mem);
            g_art_k = 1;
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, NULL);
            StretchBlt(dc, art.left, art.top, w, h, mem, 0, 0, w * k, h * k, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
        }
        DeleteDC(mem);
        SelectObject(dc, g_font);
        text_parts(dc);
    }
    paint_gamepads(dc);
    paint_strip(dc);
}

/* ---- pressing ----------------------------------------------------------------- */

static void invalidate_part(int i)
{
    RECT r;
    if (!g_panel || i < 0 || i >= g_nlayout) return;
    part_rect(&g_layout[i], &r);
    InflateRect(&r, S(4), S(4));
    InvalidateRect(g_panel, &r, FALSE);
}

static void invalidate_stick(int port)
{
    RECT r;
    if (!g_panel || port < 0 || port >= OSI_PLAYERS) return;
    SetRect(&r, (int)(g_disc[port].cx - g_disc[port].r) - S(2), (int)(g_disc[port].cy - g_disc[port].r) - S(2),
            (int)(g_disc[port].cx + g_disc[port].r) + S(2), (int)(g_disc[port].cy + g_disc[port].r) + S(2));
    InvalidateRect(g_panel, &r, FALSE);
}

static void set_stick(int port, unsigned mask)
{
    if (port < 0 || port >= OSI_PLAYERS || g_stick_mask[port] == mask) return;
    g_stick_mask[port] = mask;
    osisession_pointer_joy(g_session, port, mask);
}

/* Lets go of what the pointer holds in this window (only that: the main window
 * releases its own keys). A session action fires on release inside its
 * button, like any button. */
static void mouse_release(int fire_action)
{
    const int part = g_mouse_part, act = g_mouse_action, port = g_mouse_port;
    g_mouse_part = -1;
    g_mouse_port = -1;
    g_mouse_action = -1;
    set_stick(0, 0);
    set_stick(1, 0);
    if (part >= 0 && part < g_nlayout) {
        const osi_control *c = &g_layout[part];
        if (c->target >= 0) osisession_pointer_press(g_session, c->target, 0);
        invalidate_part(part);
    }
    if (act >= 0) {
        if (fire_action) osisession_sysaction_post(g_session, act == SB_ACT_POWER ? OSI_SYSACT_POWER_CYCLE
                                                                                   : OSI_SYSACT_DEBUG_STOP);
        if (g_panel) InvalidateRect(g_panel, &g_btn_rc[act], FALSE);
    }
    if (port >= 0) invalidate_stick(port);
}

static void set_hint(const char *text)
{
    snprintf(g_hint, sizeof g_hint, "%s", text);
    if (g_panel) InvalidateRect(g_panel, &g_hint_rc, FALSE);
}

#define IDLE_HINT "Click a key to press it; drag a joystick base to tilt it. Map rebinds."

static void set_map_state(int state)
{
    g_map_state = state;
    if (state < 0) {
        if (g_panel) KillTimer(g_panel, IDT_CAPTURE);
        osisession_gamepad_capture_cancel(g_session);
    }
    if (state == -2) {
        set_hint(IDLE_HINT);
    } else if (state == -1) {
        set_hint("Click a control to remap. Esc finishes.");
    } else {
        char msg[200];
        mouse_release(0);
        snprintf(msg, sizeof msg, "Press a key or a gamepad button for %s. Esc cancels.", osi_target_name(state));
        set_hint(msg);
        osisession_gamepad_capture_begin(g_session);
        if (g_panel) SetTimer(g_panel, IDT_CAPTURE, 50, NULL);
    }
    if (g_panel) {
        InvalidateRect(g_panel, NULL, FALSE);
        refresh_held();
    }
}

/* After a rebind: what it is now, and whom it was taken from. */
static void bound_hint(const char *what, const char *stolen)
{
    char msg[260];
    if (stolen[0]) snprintf(msg, sizeof msg, "Bound %s (it was %s's)", what, stolen);
    else snprintf(msg, sizeof msg, "Bound %s", what);
    set_hint(msg);
}

/* ---- layout --------------------------------------------------------------------- */

static int machine_now(void)
{
    const int m = osisession_get_int(g_session, "machine", OSI_MACHINE_C1P_SERIES2);
    return m >= 0 && m < OSI_MACHINE_COUNT ? m : OSI_MACHINE_C1P_SERIES2;
}

/* The keyboard and joysticks, the gamepad rows, the Map row: the window is
 * this size always. */
static void layout_static(void)
{
    const int left = S(MARGIN);
    int y = S(MARGIN), i, x, content_w;
    static const int bw[SB_COUNT] = { MAP_W, DEFAULTS_W, SHOW_W, ACT_W, ACT_W, HELP_W };

    g_layout = osisession_controls_layout(machine_now(), &g_nlayout, &g_lw, &g_lh);
    g_u = (double)U96 * g_dpi / 96.0;
    content_w = (int)ceil((double)g_lw * g_u);
    g_total_w = 2 * left + content_w;

    g_ox = left;
    g_oy = y;
    SetRect(&g_case_rc, left, y, left + content_w, (int)ceil(y + (double)g_lh * g_u));
    InflateRect(&g_case_rc, S(2), S(2));
    y = (int)ceil(y + (double)g_lh * g_u) + S(10);

    for (i = 0; i < g_nlayout; i++) {
        const osi_control *c = &g_layout[i];
        if (c->kind == OSI_CTL_STICK && c->port >= 0 && c->port < OSI_PLAYERS) {
            g_disc[c->port].cx = g_ox + ((double)c->x + c->w / 2) * g_u;
            g_disc[c->port].cy = g_oy + ((double)c->y + c->h / 2) * g_u;
            g_disc[c->port].r = (double)c->w / 2 * g_u;
        }
    }

    SetRect(&g_gp_head_rc, left, y, left + content_w, y + S(HEAD_H));
    y += S(HEAD_H);
    for (i = 0; i < PAD_ROWS; i++) {
        SetRect(&g_gp_row_rc[i], left, y, left + content_w, y + S(ROW_H));
        y += S(ROW_H) + S(2);
    }
    SetRect(&g_gp_rc, left, g_gp_head_rc.top, left + content_w, y);
    y += S(8);

    x = left;
    for (i = 0; i < SB_COUNT; i++) {
        if (i == SB_HELP) x = left + content_w - S(HELP_W);
        SetRect(&g_btn_rc[i], x, y, x + S(bw[i]), y + S(BTN_H));
        x += S(bw[i]) + S(6);
        if (i == SB_SHOW) x += S(8);
    }
    y += S(BTN_H) + S(6);
    SetRect(&g_hint_rc, left, y, left + content_w, y + S(20));
    g_total_h = y + S(20) + S(MARGIN);
}

static void rebuild(void)
{
    mouse_release(0);
    if (g_panel && GetCapture() == g_panel) ReleaseCapture();
    g_built_machine = machine_now();
    make_fonts();
    layout_static();
    memset(g_shown, 0, sizeof g_shown);
    if (g_panel) {
        InvalidateRect(g_panel, NULL, FALSE);
        refresh_held();
    }
}

/* ---- polling -------------------------------------------------------------------------- */

/* What the machine sees held, lit. */
static void refresh_held(void)
{
    int i;
    if (!g_panel || g_map_state != -2) return;
    for (i = 0; i < g_nlayout; i++) {
        const osi_control *c = &g_layout[i];
        unsigned char now;
        if (c->target < 0) continue;
        now = osisession_target_held(g_session, c->target) != 0;
        if (now != g_shown[c->target]) {
            g_shown[c->target] = now;
            invalidate_part(i);
            if (c->port >= 0 && c->kind != OSI_CTL_STICK) invalidate_stick(c->port);
        }
    }
}

/* Hot-plugged pads, auto-assignment changes, and the machine changed in
 * Preferences. */
static void refresh_pads(void)
{
    pads_state now;
    int i;
    memset(&now, 0, sizeof now);
    now.generation = osisession_gamepad_generation(g_session);
    now.count = osisession_gamepad_count(g_session);
    for (i = 0; i < PAD_ROWS && i < now.count; i++) {
        now.assign[i] = osisession_gamepad_assignment(g_session, i);
        now.effective[i] = osisession_gamepad_effective_port(g_session, i);
    }
    if (memcmp(&now, &g_pads_shown, sizeof now) != 0) {
        g_pads_shown = now;
        InvalidateRect(g_panel, &g_gp_rc, FALSE);
    }
    if (g_built_machine != machine_now())
        rebuild();
}

/* ---- keys ------------------------------------------------------------------------------ */

static void hide_panel(void)
{
    set_map_state(-2);
    mouse_release(0);
    if (GetCapture() == g_panel) ReleaseCapture();
    g_swallow_vk = 0;
    ShowWindow(g_panel, SW_HIDE);
}

/* A key while Map is armed: 1 if Map took it. Waiting for a target, a key is
 * not typing; waiting for a binding, the key is the binding (not F9, F11 or
 * F12, which are the app's). */
int osi_controllers_map_key(UINT msg, WPARAM vk, LPARAM lp)
{
    const int down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;

    if (!g_panel) return 0;
    if (g_swallow_vk && vk == g_swallow_vk) {
        if (!down) g_swallow_vk = 0;
        return 1;
    }
    if (g_map_state == -2) return 0;
    if (vk == VK_F9 || vk == VK_F11 || vk == VK_F12) return 0;
    if (msg == WM_SYSKEYDOWN && vk == VK_F4) return 0;
    if (!down || (lp & (1 << 30))) return 1;
    if (vk == VK_ESCAPE) {
        set_map_state(g_map_state >= 0 ? -1 : -2);
        g_swallow_vk = vk;
        return 1;
    }
    if (g_map_state >= 0) {
        char stolen[128], name[32];
        const int target = g_map_state;
        const uint32_t ks = osi_keysym_from_msg(vk, lp);
        if (!ks) return 1;              /* nothing to call it: keep waiting */
        stolen[0] = '\0';
        osisession_binding_set_key(g_session, target, ks, stolen, sizeof stolen);
        osisession_keysym_name(ks, name, sizeof name);
        g_swallow_vk = vk;
        set_map_state(-1);              /* stay armed: remapping several in a row is normal */
        bound_hint(name, stolen);
    }
    return 1;
}

/* A key with the window focused: 1 if taken. */
static int panel_key(UINT msg, WPARAM vk, LPARAM lp)
{
    const int down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
    uint32_t ks;
    int sa;

    if (osi_controllers_map_key(msg, vk, lp)) return 1;
    if (vk == VK_F9) {
        if (down && !(lp & (1 << 30))) hide_panel();
        return 1;
    }
    if (osi_app_key(vk)) {
        /* the main window's shortcuts, as if it had the focus (F1 is this window's own Help) */
        if (vk == VK_F1) return 0;
        if (g_parent && down) SendMessageA(g_parent, msg, vk, lp);
        return 1;
    }
    ks = osi_keysym_from_msg(vk, lp);
    if (down && msg == WM_KEYDOWN && ks && (sa = osisession_key_sysaction(g_session, ks)) >= 0) {
        /* the main window runs these */
        if (!(lp & (1 << 30))) osisession_sysaction_post(g_session, sa);
        return 1;
    }
    return osi_forward_key(g_session, msg, vk, lp);
}

/* Exactly the laid-out client size, whatever the frame is at this DPI. */
static void fit_client(void)
{
    RECT wr, cr;
    GetWindowRect(g_panel, &wr);
    GetClientRect(g_panel, &cr);
    if (cr.right == g_total_w && cr.bottom == g_total_h) return;
    SetWindowPos(g_panel, NULL, 0, 0, (wr.right - wr.left) - cr.right + g_total_w,
                 (wr.bottom - wr.top) - cr.bottom + g_total_h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* The window's outer size for the laid-out client. */
static void window_size(HWND hwnd, SIZE *sz)
{
    RECT wr, cr;
    if (hwnd && GetWindowRect(hwnd, &wr) && GetClientRect(hwnd, &cr) && cr.right > 0) {
        sz->cx = (wr.right - wr.left) - cr.right + g_total_w;
        sz->cy = (wr.bottom - wr.top) - cr.bottom + g_total_h;
    } else {
        SetRect(&wr, 0, 0, g_total_w, g_total_h);
        AdjustWindowRectEx(&wr, PANEL_STYLE, FALSE, PANEL_EXSTYLE);
        sz->cx = wr.right - wr.left;
        sz->cy = wr.bottom - wr.top;
    }
}

static void rescale(int dpi)
{
    g_dpi = dpi;
    rebuild();
}

/* ---- the mouse ------------------------------------------------------------------------ */

/* The layout part under a client point, or -1. */
static int part_at(POINT p)
{
    if (!g_layout) return -1;
    return osisession_controls_hit(machine_now(), (float)((p.x - g_ox) / g_u), (float)((p.y - g_oy) / g_u));
}

/* A stick drag: where the pointer is from the base's centre decides which of
 * the eight directions is held, none near the middle. */
static void stick_follow(int port, POINT p)
{
    const double dx = p.x - g_disc[port].cx, dy = p.y - g_disc[port].cy, r = g_disc[port].r;
    set_stick(port, osisession_stick_from_vector((float)dx, (float)dy, (float)r));
    invalidate_stick(port);
}

static void mouse_down(HWND hwnd, POINT p, int button)
{
    int i, row, seg, b;
    SetFocus(hwnd);

    for (b = 0; b < SB_COUNT; b++) {
        if (!PtInRect(&g_btn_rc[b], p)) continue;
        if (button != 1) return;
        switch (b) {
        case SB_MAP: set_map_state(g_map_state == -2 ? -1 : -2); return;
        case SB_DEFAULTS:
            osisession_bindings_reset(g_session);
            set_hint("Every key and button is back to its default");
            InvalidateRect(hwnd, NULL, FALSE);
            return;
        case SB_SHOW:
            g_show_bindings = !g_show_bindings;
            osisession_set_int(g_session, "controllers_show_bindings", g_show_bindings);
            InvalidateRect(hwnd, NULL, FALSE);
            return;
        case SB_HELP: osi_help_show(hwnd, "controllers"); return;
        default:
            if (g_map_state != -2) {                 /* armed: picks the action */
                set_map_state(strip_target(b));
            } else {
                mouse_release(0);
                g_mouse_action = b;
                SetCapture(hwnd);
                InvalidateRect(hwnd, &g_btn_rc[b], FALSE);
            }
            return;
        }
    }
    for (row = 0; row < PAD_ROWS && row < osisession_gamepad_count(g_session); row++)
        for (seg = 0; seg < 3; seg++) {
            RECT r;
            segment_rect(row, seg, &r);
            if (PtInRect(&r, p) && button == 1) {
                /* 0 = automatic (connection order), 1-2 = that player */
                osisession_gamepad_assign(g_session, row, seg - 1);
                refresh_pads();
                InvalidateRect(hwnd, &g_gp_rc, FALSE);
                return;
            }
        }

    i = part_at(p);
    if (i < 0 || button != 1) return;
    {
        const osi_control *c = &g_layout[i];
        if (g_map_state != -2) {
            /* armed: picks (or changes) the target */
            if (c->target >= 0 && c->kind != OSI_CTL_STICK) set_map_state(c->target);
            return;
        }
        mouse_release(0);
        switch (c->kind) {
        case OSI_CTL_STICK:
            g_mouse_port = c->port;
            stick_follow(c->port, p);
            break;
        case OSI_CTL_KEY:
        case OSI_CTL_LATCH:
        case OSI_CTL_BREAK:
        case OSI_CTL_JOY_DIR:
        case OSI_CTL_JOY_FIRE:
            if (c->target < 0) return;
            g_mouse_part = i;
            osisession_pointer_press(g_session, c->target, 1);
            break;
        default:
            return;
        }
        invalidate_part(i);
        SetCapture(hwnd);
        refresh_held();
    }
}

static void mouse_move(HWND hwnd, POINT p)
{
    if (g_mouse_port >= 0) {
        stick_follow(g_mouse_port, p);
        return;
    }
    if (g_mouse_part >= 0) {
        /* dragged off what it holds: let go, as a button does */
        if (g_mouse_part >= g_nlayout || part_at(p) != g_mouse_part) {
            mouse_release(0);
            if (GetCapture() == hwnd) ReleaseCapture();
            refresh_held();
        }
        return;
    }
    if (g_mouse_action >= 0 && !PtInRect(&g_btn_rc[g_mouse_action], p)) {
        mouse_release(0);
        if (GetCapture() == hwnd) ReleaseCapture();
    }
}

static void mouse_up(HWND hwnd)
{
    if (g_mouse_part >= 0 || g_mouse_port >= 0 || g_mouse_action >= 0) {
        mouse_release(1);
        refresh_held();
    }
    if (GetCapture() == hwnd) ReleaseCapture();
}

/* ---- the window ----------------------------------------------------------------------- */

static LRESULT CALLBACK panel_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        /* Off-screen first: the held highlights repaint at 25 Hz. */
        RECT inv = ps.rcPaint;
        HDC mem;
        HBITMAP bmp;
        HGDIOBJ oldbmp, oldfont;
        const int w = inv.right - inv.left, h = inv.bottom - inv.top;
        if (w <= 0 || h <= 0) { EndPaint(hwnd, &ps); return 0; }
        mem = CreateCompatibleDC(dc);
        bmp = CreateCompatibleBitmap(dc, w, h);
        oldbmp = SelectObject(mem, bmp);
        oldfont = SelectObject(mem, g_font);
        SetViewportOrgEx(mem, -inv.left, -inv.top, NULL);
        paint_rect(mem, &inv);
        SetViewportOrgEx(mem, 0, 0, NULL);
        BitBlt(dc, inv.left, inv.top, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldfont);
        SelectObject(mem, oldbmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;

    case WM_LBUTTONDOWN: {
        POINT p;
        p.x = GET_X_LPARAM(lp);
        p.y = GET_Y_LPARAM(lp);
        mouse_down(hwnd, p, 1);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT p;
        p.x = GET_X_LPARAM(lp);
        p.y = GET_Y_LPARAM(lp);
        mouse_move(hwnd, p);
        return 0;
    }
    case WM_LBUTTONUP:
        /* released wherever the mouse ended up: capture means this arrives
         * even if the pointer left the part */
        mouse_up(hwnd);
        return 0;
    case WM_CAPTURECHANGED:
        /* lost the mouse some other way (Alt+Tab mid-press): let go */
        if ((HWND)lp != hwnd) {
            mouse_release(0);
            refresh_held();
        }
        return 0;
    case WM_TIMER:
        if (wp == IDT_CAPTURE) {
            int button;
            if (g_map_state < 0) {
                KillTimer(hwnd, IDT_CAPTURE);
            } else if (osisession_gamepad_capture_poll(g_session, &button)) {
                char stolen[128];
                const int target = g_map_state;
                stolen[0] = '\0';
                osisession_binding_set_button(g_session, target, button, stolen, sizeof stolen);
                set_map_state(-1);   /* stay armed: remapping several in a row is normal */
                bound_hint(osi_pad_button_name(button), stolen);
            }
        } else if (wp == IDT_HELD) {
            refresh_held();
        } else if (wp == IDT_PADS) {
            refresh_pads();
        }
        return 0;

    /* WM_SYSKEY* too: a bound Alt is the console's */
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP:
        if (panel_key(msg, wp, lp)) return 0;
        break;
    case WM_SYSCHAR:
        /* Alt+letter: the main window's menu mnemonics, as when it has the focus */
        if (wp != ' ' && g_parent) { SendMessageA(g_parent, msg, wp, lp); return 0; }
        break;

    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            const HWND other = (HWND)lp;
            mouse_release(0);
            if (GetCapture() == hwnd) ReleaseCapture();
            g_swallow_vk = 0;       /* its release goes elsewhere */
            /* Leaving the app: nothing typed here stays held (within it, the
             * window that gets the key-up lets go). */
            if (!other || GetWindowThreadProcessId(other, NULL) != GetCurrentThreadId())
                osisession_release_all(g_session);
            refresh_held();
        }
        break;                      /* DefWindowProc gives the window the focus */
    case WM_SHOWWINDOW:
        if (wp) {
            refresh_held();
            SetTimer(hwnd, IDT_HELD, 40, NULL);
            SetTimer(hwnd, IDT_PADS, 250, NULL);
        } else {
            KillTimer(hwnd, IDT_HELD);
            KillTimer(hwnd, IDT_PADS);
        }
        break;
    case WM_GETMINMAXINFO:
        /* Fixed: the size limits say so too, so neither maximizing nor a
         * compositor (Wine passes them on) makes it any other size. */
        if (g_total_w) {
            MINMAXINFO *mm = (MINMAXINFO *)lp;
            SIZE sz;
            window_size(hwnd, &sz);
            mm->ptMinTrackSize.x = mm->ptMaxTrackSize.x = mm->ptMaxSize.x = sz.cx;
            mm->ptMinTrackSize.y = mm->ptMaxTrackSize.y = mm->ptMaxSize.y = sz.cy;
            return 0;
        }
        break;
    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)lp;
        rescale(HIWORD(wp));
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        fit_client();
        return 0;
    }
    case WM_CLOSE:
        /* Hide, do not destroy: a remap and the position survive closing it. */
        hide_panel();
        return 0;
    case WM_DESTROY:
        /* with the main window: the next toggle starts afresh */
        mouse_release(0);
        set_map_state(-2);
        g_panel = NULL;
        g_built_machine = -1;
        free_fonts();
        break;
    default:
        break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static int create_panel(void)
{
    static int registered;
    HINSTANCE inst = GetModuleHandleA(NULL);
    RECT want;

    {   /* "controllers_show_bindings"; the older spellings are read when it is absent */
        int saved = osisession_get_int(g_session, "controllers_show_bindings", -1);
        if (saved < 0) saved = osisession_get_int(g_session, "controllers_bindings", -1);
        if (saved < 0) saved = osisession_get_int(g_session, "controllers_key_names", -1);
        if (saved < 0) saved = osisession_get_int(g_session, "show_bindings", -1);
        g_show_bindings = saved > 0;
    }

    if (!registered) {
        WNDCLASSEXA wc;
        memset(&wc, 0, sizeof wc);
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = panel_proc;    /* no CS_DBLCLKS: fast clicks stay press/release pairs */
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = PANEL_CLASS;
        registered = RegisterClassExA(&wc) != 0;
    }
    if (!g_accent_brush)
        g_accent_brush = CreateSolidBrush(rgb_of(OSISESSION_ACCENT_RGB));
    g_dpi = osi_window_dpi(g_parent);
    make_fonts();
    layout_static();

    SetRect(&want, 0, 0, g_total_w, g_total_h);
    /* A tool window with a caption and no thick frame or maximize box: it is
     * exactly the size of its contents, and stays off the taskbar. */
    AdjustWindowRectEx(&want, PANEL_STYLE, FALSE, PANEL_EXSTYLE);
    g_panel = CreateWindowExA(PANEL_EXSTYLE, PANEL_CLASS, "Controllers", PANEL_STYLE,
                              CW_USEDEFAULT, CW_USEDEFAULT, want.right - want.left, want.bottom - want.top,
                              g_parent, NULL, inst, NULL);
    if (!g_panel) return 0;
    osi_help_set_context(g_panel, "controllers", 1);
    rescale(osi_window_dpi(g_panel));    /* placed on another monitor than the main window */
    fit_client();
    memset(&g_pads_shown, 0, sizeof g_pads_shown);
    memset(g_shown, 0, sizeof g_shown);
    set_map_state(-2);
    return 1;
}

static void show_panel(void)
{
    if (g_built_machine != machine_now())
        rebuild();
    refresh_pads();
    ShowWindow(g_panel, SW_SHOW);
    SetForegroundWindow(g_panel);
}

void osi_controllers_window_toggle(HWND parent, osisession *session)
{
    g_session = session;
    if (parent)
        g_parent = parent;
    if (!g_panel && !create_panel())
        return;
    if (IsWindowVisible(g_panel))
        hide_panel();
    else
        show_panel();
}

int osi_controllers_window_visible(void)
{
    return g_panel && IsWindowVisible(g_panel);
}

void osi_controllers_window_refresh(void)
{
    if (!g_panel)
        return;
    if (IsWindowVisible(g_panel)) {
        refresh_pads();             /* rebuilds if the machine changed */
        InvalidateRect(g_panel, NULL, FALSE);
    } else {
        g_built_machine = -1;       /* rebuilt when next shown */
    }
}
