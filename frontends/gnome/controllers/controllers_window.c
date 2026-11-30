/*
 * The Controllers window -- the Challenger 1P as a player sees it: the putty
 * keyboard deck under the CHALLENGER 1P nameplate (53 black keys with white
 * legends and the SHIFT LOCK lamp), and the two joysticks below it. Everything
 * is drawn from the session's layout (osisession_controls_layout, in units of
 * one key pitch) and hit-tested with osisession_controls_hit, so every
 * frontend shows the same machine.
 *
 * Mouse: a press on a key, BREAK, an arrow or a FIRE button holds it (the raw
 * press and release, a GtkGestureDrag rather than a click: the C1P scans its
 * keyboard on its own schedule and a press that lasts only an instant falls
 * between scans); SHIFT LOCK toggles on the press. A drag from a joystick base
 * tilts that stick (osisession_stick_from_vector -> osisession_pointer_joy).
 * Losing the focus, hiding and the pointer leaving a held key let go of
 * whatever the mouse holds here.
 *
 * What the machine sees held -- keyboard, gamepads and this window together
 * (osisession_target_held) -- is polled every frame and painted in the accent,
 * so the window doubles as a keyboard and gamepad tester.
 *
 * Keys typed with the window active go through the main window
 * (osi_window_key), so the machine, F9 and the shortcuts behave the same
 * whichever window has the focus.
 *
 * FIXED SIZE, FLOATING: one drawing area of one size, the labels ellipsize
 * rather than grow, and the window is not resizable, so neither Map mode nor
 * a long gamepad name changes its size and tiling compositors float it. It is
 * hidden at startup (F9 or the menu shows it).
 *
 * SINGLETON, hidden rather than destroyed, so a remap survives closing it.
 * Its timer runs only while it is on screen.
 *
 * MAP MODE: the Map button arms a two-step rebind -- click a part to pick
 * the target, then press a keyboard key OR a gamepad button. While armed the
 * same gestures pick the target instead of pressing, every part shows the
 * key bound to it, and typed keys are not typed into the machine; once a
 * target is picked the other parts are greyed. Rebinding steals the key
 * from whatever held it. Escape cancels. Clear takes the picked target's key
 * and button away, Defaults puts every binding back.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "controllers_window.h"

#include "../help/help_window.h"
#include "../window.h"

#include <math.h>
#include <pango/pangocairo.h>
#include <string.h>

#define U 40.0                  /* pixels per layout unit (one key pitch) */
#define MARGIN 8                /* around the layout */
#define MAX_PARTS 96

/* ---- singleton state ------------------------------------------------------ */

static GtkWidget *g_window;
static GtkWindow *g_parent;     /* the OsiWindow: typed keys go through it */
static osisession *g_session;
static AdwWindowTitle *g_title;
static GtkWidget *g_console;    /* the drawing area */

static const osi_control *g_layout;     /* osisession_controls_layout: static */
static int g_n_parts;
static float g_lw, g_lh;
static gboolean g_lit[MAX_PARTS];       /* what the machine sees held */
static int g_hover = -1;                /* the part under the pointer */
static int g_pressed = -1;              /* a part the mouse holds */
static int g_machine = -1;              /* what the title shows */

/* The stick the mouse is dragging. */
static struct {
    gboolean active;
    int port;
    double cx, cy, r;           /* the stick base, pixels */
} g_drag;

/* Map mode: -2 idle, -1 armed and waiting for a target, >= 0 waiting for a
 * key or pad button to bind to that target. */
static int g_map_state = -2;
static GtkWidget *g_map_button, *g_clear_button;
static GtkWidget *g_map_hint;
static GtkWidget *g_show_bindings;
#define MAX_PADS    8           /* pads listed (SDL opens few more) */
#define PAD_ROWS    3           /* pad rows the window reserves; more scroll */
#define PAD_ROW_H   36          /* one row's height, px */
#define PAD_GAP     4
static GtkWidget *g_pad_box;
static GtkWidget *g_pad_eff[MAX_PADS];  /* each pad's "drives joystick N" */
static int g_npad_rows;
static unsigned g_pad_generation = (unsigned)-1;
static guint g_capture_timer;
static guint g_swallow_code;    /* the key Map took: its repeats and release too */
static guint g_info_timer;

static void refresh_all(void);

/* "controllers_show_bindings" */
static gboolean show_bindings_saved(void)
{
    return osisession_get_int(g_session, "controllers_show_bindings", 0) > 0;
}

/* ---- small helpers ---------------------------------------------------------- */

static void rgb(cairo_t *cr, guint32 c)
{
    cairo_set_source_rgb(cr, ((c >> 16) & 0xFF) / 255.0, ((c >> 8) & 0xFF) / 255.0,
                         (c & 0xFF) / 255.0);
}

static guint32 mix(guint32 a, guint32 b, double t)
{
    guint32 out = 0;
    int s;
    for (s = 16; s >= 0; s -= 8) {
        double ca = (a >> s) & 0xFF, cb = (b >> s) & 0xFF;
        out |= (guint32)(ca + (cb - ca) * t + 0.5) << s;
    }
    return out;
}

static void rrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

/* A host key's name as a small legend: the long ones shortened to fit. */
static void legend_name(guint32 keysym, char *dst, int dstsz)
{
    char name[32];
    osisession_keysym_name(keysym, name, sizeof name);
    if (g_str_has_prefix(name, "Keypad "))
        g_snprintf(dst, dstsz, "KP %s", name + 7);
    else if (g_str_has_prefix(name, "Left "))
        g_snprintf(dst, dstsz, "L %s", name + 5);
    else if (g_str_has_prefix(name, "Right "))
        g_snprintf(dst, dstsz, "R %s", name + 6);
    else if (!strcmp(name, "Backspace"))
        g_snprintf(dst, dstsz, "BkSp");
    else if (!strcmp(name, "Escape"))
        g_snprintf(dst, dstsz, "Esc");
    else
        g_snprintf(dst, dstsz, "%s", name);
}

static gboolean showing_bindings(void)
{
    return g_map_state != -2 ||
           gtk_check_button_get_active(GTK_CHECK_BUTTON(g_show_bindings));
}

static int machine_now(void)
{
    int m = osisession_get_int(g_session, "machine", OSI_MACHINE_C1P_SERIES2);
    return m >= 0 && m < OSI_MACHINE_COUNT ? m : OSI_MACHINE_C1P_SERIES2;
}

/* The binding legend for a target, or "" when none or not shown. */
static void bound_text(int target, char *dst, int dstsz)
{
    osi_binding b;
    dst[0] = '\0';
    if (target < 0 || !showing_bindings()) return;
    b = osisession_binding_get(g_session, target);
    if (b.keysym)
        legend_name(b.keysym, dst, dstsz);
    else
        g_snprintf(dst, dstsz, "\xe2\x80\x94");
}

/* ---- geometry ---------------------------------------------------------------- */

static double px_x(double ux) { return MARGIN + ux * U; }
static double px_y(double uy) { return MARGIN + uy * U; }

static int console_width(void)
{
    return (int)(2 * MARGIN + g_lw * U + 0.5);
}

static int console_height(void)
{
    return (int)(2 * MARGIN + g_lh * U + 0.5);
}

/* The stick base (centre, radius in pixels) of a port, or FALSE. */
static gboolean stick_of(int port, double *cx, double *cy, double *r)
{
    int i;
    for (i = 0; i < g_n_parts; i++)
        if (g_layout[i].kind == OSI_CTL_STICK && g_layout[i].port == port) {
            *cx = px_x(g_layout[i].x + g_layout[i].w / 2);
            *cy = px_y(g_layout[i].y + g_layout[i].h / 2);
            *r = g_layout[i].w * U / 2;
            return TRUE;
        }
    return FALSE;
}

/* ---- drawing ------------------------------------------------------------------- */

#define COL_ACCENT OSISESSION_ACCENT_RGB
#define COL_DARK_INK 0x1E1A14

typedef struct {
    gboolean held, selected, dim, hot;
} PartState;

static PartState part_state(int i)
{
    const osi_control *c = &g_layout[i];
    PartState st;
    const gboolean armed = g_map_state != -2;
    st.held = g_lit[i] || g_pressed == i;
    st.selected = g_map_state >= 0 && c->target >= 0 && g_map_state == c->target;
    st.dim = armed && (c->target < 0 || (g_map_state >= 0 && !st.selected));
    st.hot = g_hover == i && !st.held;
    return st;
}

static void rgba_rgb(cairo_pattern_t *g, double off, guint32 c)
{
    cairo_pattern_add_color_stop_rgb(g, off, ((c >> 16) & 0xFF) / 255.0,
                                     ((c >> 8) & 0xFF) / 255.0, (c & 0xFF) / 255.0);
}

/* Text in a box, in an absolute pixel size, with a letter gap if wanted. */
static void text_box(cairo_t *cr, GtkWidget *w, const char *text, double px, gboolean bold,
                     guint32 colour, double x, double y, double bw, double bh, double gap)
{
    PangoLayout *l = gtk_widget_create_pango_layout(w, text);
    PangoFontDescription *fd = pango_font_description_new();
    int tw, th;

    pango_font_description_set_family(fd, "Sans");
    pango_font_description_set_weight(fd, bold ? PANGO_WEIGHT_HEAVY : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_absolute_size(fd, px * PANGO_SCALE);
    pango_layout_set_font_description(l, fd);
    if (gap > 0) {
        PangoAttrList *al = pango_attr_list_new();
        pango_attr_list_insert(al, pango_attr_letter_spacing_new((int)(gap * PANGO_SCALE)));
        pango_layout_set_attributes(l, al);
        pango_attr_list_unref(al);
    }
    pango_layout_set_width(l, (int)(bw * PANGO_SCALE));
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
    pango_layout_get_pixel_size(l, &tw, &th);
    rgb(cr, colour);
    cairo_move_to(cr, x, y + (bh - th) / 2.0);
    pango_cairo_show_layout(cr, l);
    cairo_new_path(cr);
    pango_font_description_free(fd);
    g_object_unref(l);
}

/* The window's text colour, for captions on the window background. */
static guint32 window_ink(GtkWidget *w)
{
    GdkRGBA c;
    gtk_widget_get_color(w, &c);
    return ((guint32)(c.red * 255 + 0.5) << 16) | ((guint32)(c.green * 255 + 0.5) << 8) |
           (guint32)(c.blue * 255 + 0.5);
}

static void draw_deck(cairo_t *cr, const osi_control *c)
{
    const double x = px_x(c->x), y = px_y(c->y), w = c->w * U, h = c->h * U;
    cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
    rgba_rgb(g, 0, mix(OSI_SKIN_DECK_RGB, 0xFFFFFF, 0.10));
    rgba_rgb(g, 1, OSI_SKIN_DECK_RGB);
    rrect(cr, x, y, w, h, 14);
    cairo_set_source(cr, g);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(g);
    rgb(cr, OSI_SKIN_DECK_DARK);
    cairo_set_line_width(cr, 3);
    cairo_stroke(cr);
    /* a shaded lower edge */
    rrect(cr, x + 1.5, y + 1.5, w - 3, h - 3, 13);
    rgb(cr, mix(OSI_SKIN_DECK_DARK, OSI_SKIN_DECK_RGB, 0.5));
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static void draw_plate(cairo_t *cr, GtkWidget *wd, const osi_control *c)
{
    const double x = px_x(c->x), y = px_y(c->y), w = c->w * U, h = c->h * U;
    cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
    rgba_rgb(g, 0, mix(OSI_SKIN_PLATE_RGB, 0xFFFFFF, 0.30));
    rgba_rgb(g, 0.5, OSI_SKIN_PLATE_RGB);
    rgba_rgb(g, 1, mix(OSI_SKIN_PLATE_RGB, 0x000000, 0.18));
    rrect(cr, x, y, w, h, 4);
    cairo_set_source(cr, g);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(g);
    rgb(cr, mix(OSI_SKIN_PLATE_RGB, 0x000000, 0.45));
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    /* brushed lines */
    cairo_save(cr);
    rrect(cr, x, y, w, h, 4);
    cairo_clip(cr);
    cairo_set_line_width(cr, 0.5);
    {
        double yy;
        int k = 0;
        for (yy = y + 2; yy < y + h; yy += 3, k++) {
            rgb(cr, k % 2 ? 0xFFFFFF : 0x000000);
            cairo_set_source_rgba(cr, k % 2 ? 1 : 0, k % 2 ? 1 : 0, k % 2 ? 1 : 0, 0.05);
            cairo_move_to(cr, x, yy);
            cairo_line_to(cr, x + w, yy);
            cairo_stroke(cr);
        }
    }
    cairo_restore(cr);
    text_box(cr, wd, c->label ? c->label : "", h * 0.62, TRUE, OSI_SKIN_PLATE_TEXT,
             x, y, w, h, 3);
}

/* Fills a key's rounded body: shadow side, face with a lighter top. */
static void draw_key_body(cairo_t *cr, double x, double y, double w, double h, guint32 face,
                          gboolean down)
{
    const double lift = down ? 1 : 3;
    cairo_pattern_t *g;

    rrect(cr, x, y + 2, w, h - 2, 6);
    rgb(cr, mix(face, 0x000000, 0.55));
    cairo_fill(cr);
    g = cairo_pattern_create_linear(0, y, 0, y + h - lift);
    rgba_rgb(g, 0, mix(face, 0xFFFFFF, 0.14));
    rgba_rgb(g, 0.45, face);
    rgba_rgb(g, 1, face);
    rrect(cr, x, y + (down ? 2 : 0), w, h - lift - (down ? 0 : 0), 6);
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
}

static void draw_key(cairo_t *cr, GtkWidget *wd, int i, PartState st)
{
    const osi_control *c = &g_layout[i];
    const double x = px_x(c->x), y = px_y(c->y), w = c->w * U, h = c->h * U;
    const gboolean down = c->kind == OSI_CTL_LATCH ? osisession_shift_lock(g_session) != 0
                                                   : st.held;
    const gboolean lit = st.held || st.selected;
    const double oy = down ? 2 : 0;
    guint32 face = OSI_SKIN_KEY_RGB, ink = OSI_SKIN_LEGEND_RGB;
    char bound[40];
    const char *label = c->label ? c->label : "";
    char *sp = NULL;
    gboolean two_line;
    int showbound;

    if (lit) {
        face = COL_ACCENT;
        ink = COL_DARK_INK;
    } else if (st.hot) {
        face = mix(OSI_SKIN_KEY_RGB, 0xFFFFFF, 0.16);
    }
    draw_key_body(cr, x, y, w, h, face, down);

    bound_text(c->target, bound, sizeof bound);
    showbound = bound[0] != 0;
    if (showbound) {
        text_box(cr, wd, bound, 11, TRUE, ink, x, y + oy, w, h - 4, 0);
    } else if (!*label) {
        /* the space bar: a plain long key */
    } else {
        two_line = (sp = strchr(label, ' ')) != NULL && c->w < 1.3;
        if (two_line) {
            char a[24], b[24];
            g_snprintf(a, sizeof a, "%.*s", (int)(sp - label), label);
            g_snprintf(b, sizeof b, "%s", sp + 1);
            text_box(cr, wd, a, 8.5, TRUE, ink, x, y + oy + h * 0.14, w, h * 0.34, 0);
            text_box(cr, wd, b, 8.5, TRUE, ink, x, y + oy + h * 0.42, w, h * 0.34, 0);
        } else if (strlen(label) > 1) {
            text_box(cr, wd, label, strlen(label) > 5 ? 9 : 11, TRUE, ink, x, y + oy + h * 0.22,
                     w, h * 0.6, 0);
        } else {
            text_box(cr, wd, label, 16, TRUE, ink, x, y + oy + h * 0.22, w, h * 0.7, 0);
        }
        if (c->legend && *c->legend)
            text_box(cr, wd, c->legend, 10, TRUE, lit ? ink : mix(ink, face, 0.15), x,
                     y + oy + (strcmp(c->legend, "_") == 0 ? -2 : 2), w, h * 0.38, 0);
    }
    if (c->kind == OSI_CTL_LATCH) {
        /* the lamp: lit while the lock is on */
        const gboolean on = osisession_shift_lock(g_session) != 0;
        cairo_arc(cr, x + w - 8, y + 8, 3.2, 0, 2 * G_PI);
        if (on) rgb(cr, 0xFF4A30); else rgb(cr, 0x4A1C16);
        cairo_fill(cr);
        if (on) {
            cairo_arc(cr, x + w - 8, y + 8, 6, 0, 2 * G_PI);
            cairo_set_source_rgba(cr, 1, 0.3, 0.2, 0.25);
            cairo_fill(cr);
        }
    }
    if (st.selected) {
        rrect(cr, x - 1.5, y - 1.5, w + 3, h + 3, 7);
        rgb(cr, COL_ACCENT);
        cairo_set_line_width(cr, 2.5);
        cairo_stroke(cr);
    }
}

static unsigned stick_bits(int port)
{
    unsigned b = 0;
    int a;
    for (a = 0; a < OSI_JOY_FIRE; a++)
        if (osisession_target_held(g_session, OSI_TARGET_JOY(port, a)))
            b |= 1u << a;
    return b;
}

static void draw_stick(cairo_t *cr, const osi_control *c)
{
    double cx, cy, r, kx, ky;
    unsigned bits;
    cairo_pattern_t *g;

    if (!stick_of(c->port, &cx, &cy, &r))
        return;
    bits = stick_bits(c->port);
    kx = (int)((bits >> OSI_JOY_RIGHT) & 1) - (int)((bits >> OSI_JOY_LEFT) & 1);
    ky = (int)((bits >> OSI_JOY_DOWN) & 1) - (int)((bits >> OSI_JOY_UP) & 1);
    if (kx != 0 && ky != 0) { kx *= 0.7071; ky *= 0.7071; }
    /* the base */
    cairo_arc(cr, cx, cy, r, 0, 2 * G_PI);
    rgb(cr, 0x1A191E);
    cairo_fill_preserve(cr);
    rgb(cr, 0x34333A);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
    /* the knob: eased nowhere, it just sits where the bits say */
    kx = cx + kx * r * 0.28;
    ky = cy + ky * r * 0.28;
    g = cairo_pattern_create_radial(kx - r * 0.1, ky - r * 0.12, r * 0.02, kx, ky, r * 0.3);
    rgba_rgb(g, 0, 0x5A5962);
    rgba_rgb(g, 1, 0x232227);
    cairo_arc(cr, kx, ky, r * 0.3, 0, 2 * G_PI);
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
}

static void draw_arrow(cairo_t *cr, int i, PartState st)
{
    const osi_control *c = &g_layout[i];
    const double x = px_x(c->x), y = px_y(c->y), w = c->w * U, h = c->h * U;
    const double cx = x + w / 2, cy = y + h / 2, s = fmin(w, h) * 0.26;
    const gboolean lit = st.held || st.selected;

    rrect(cr, x, y, w, h, 7);
    rgb(cr, lit ? COL_ACCENT : st.hot ? 0x4A4953 : 0x2C2B31);
    cairo_fill_preserve(cr);
    rgb(cr, 0x0E0D12);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    if (c->act_mask & (1u << OSI_JOY_UP)) {
        cairo_move_to(cr, cx, cy - s); cairo_line_to(cr, cx + s, cy + s * 0.7);
        cairo_line_to(cr, cx - s, cy + s * 0.7);
    } else if (c->act_mask & (1u << OSI_JOY_DOWN)) {
        cairo_move_to(cr, cx, cy + s); cairo_line_to(cr, cx + s, cy - s * 0.7);
        cairo_line_to(cr, cx - s, cy - s * 0.7);
    } else if (c->act_mask & (1u << OSI_JOY_LEFT)) {
        cairo_move_to(cr, cx - s, cy); cairo_line_to(cr, cx + s * 0.7, cy + s);
        cairo_line_to(cr, cx + s * 0.7, cy - s);
    } else {
        cairo_move_to(cr, cx + s, cy); cairo_line_to(cr, cx - s * 0.7, cy + s);
        cairo_line_to(cr, cx - s * 0.7, cy - s);
    }
    cairo_close_path(cr);
    rgb(cr, lit ? COL_DARK_INK : OSI_SKIN_LEGEND_RGB);
    cairo_fill(cr);
    if (st.selected) {
        rrect(cr, x - 1.5, y - 1.5, w + 3, h + 3, 8);
        rgb(cr, COL_ACCENT);
        cairo_set_line_width(cr, 2.5);
        cairo_stroke(cr);
    }
}

static void draw_fire(cairo_t *cr, GtkWidget *wd, int i, PartState st)
{
    const osi_control *c = &g_layout[i];
    const double cx = px_x(c->x + c->w / 2), cy = px_y(c->y + c->h / 2), r = c->w * U / 2;
    const gboolean lit = st.held || st.selected;
    cairo_pattern_t *g = cairo_pattern_create_radial(cx - r * 0.3, cy - r * 0.35, r * 0.1, cx, cy, r);

    cairo_arc(cr, cx, cy + 2, r, 0, 2 * G_PI);
    rgb(cr, lit ? OSISESSION_ACCENT_DARK_RGB : 0x5A0F0C);
    cairo_fill(cr);
    if (lit) {
        rgba_rgb(g, 0, 0xF0EAE0);
        rgba_rgb(g, 1, COL_ACCENT);
    } else {
        rgba_rgb(g, 0, st.hot ? 0xFF6A58 : 0xF04A3C);
        rgba_rgb(g, 1, 0xA81610);
    }
    cairo_arc(cr, cx, cy - (st.held ? 0 : 2), r, 0, 2 * G_PI);
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
    text_box(cr, wd, c->label ? c->label : "FIRE", 11, TRUE, lit ? COL_DARK_INK : 0xFFFFFF,
             cx - r, cy - r, 2 * r, 2 * r, 0);
    if (st.selected) {
        cairo_arc(cr, cx, cy, r + 2.5, 0, 2 * G_PI);
        rgb(cr, COL_ACCENT);
        cairo_set_line_width(cr, 2.5);
        cairo_stroke(cr);
    }
}

static void draw_console(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer ud)
{
    GtkWidget *widget = GTK_WIDGET(area);
    int i;
    (void)ud; (void)w; (void)h;

    if (!g_layout)
        return;
    /* the deck and the plate, then everything on them */
    for (i = 0; i < g_n_parts; i++)
        if (g_layout[i].kind == OSI_CTL_DECK) {
            if (g_map_state != -2) cairo_push_group(cr);
            draw_deck(cr, &g_layout[i]);
            if (g_map_state != -2) {
                cairo_pop_group_to_source(cr);
                cairo_paint_with_alpha(cr, 0.55);
            }
        }
    for (i = 0; i < g_n_parts; i++) {
        const osi_control *c = &g_layout[i];
        const PartState st = part_state(i);
        const gboolean dim = st.dim && c->kind != OSI_CTL_DECK;

        if (c->kind == OSI_CTL_DECK)
            continue;
        if (c->kind == OSI_CTL_CAPTION) {
            text_box(cr, widget, c->label, 14, TRUE, window_ink(widget), px_x(c->x), px_y(c->y),
                     c->w * U, c->h * U, 0);
            continue;
        }
        if (dim) cairo_push_group(cr);
        switch (c->kind) {
        case OSI_CTL_KEY:
        case OSI_CTL_LATCH:
        case OSI_CTL_BREAK:
            draw_key(cr, widget, i, st);
            break;
        case OSI_CTL_PLATE:
            draw_plate(cr, widget, c);
            break;
        case OSI_CTL_STICK:
            draw_stick(cr, c);
            break;
        case OSI_CTL_JOY_DIR:
            draw_arrow(cr, i, st);
            break;
        case OSI_CTL_JOY_FIRE:
            draw_fire(cr, widget, i, st);
            break;
        default:
            break;
        }
        if (dim) {
            cairo_pop_group_to_source(cr);
            cairo_paint_with_alpha(cr, 0.4);
        }
    }
}

/* ---- pointer ---------------------------------------------------------------------- */

static int console_hit(double x, double y)
{
    return osisession_controls_hit(machine_now(), (float)((x - MARGIN) / U),
                                   (float)((y - MARGIN) / U));
}

/* Lets go of everything the mouse holds. */
static void mouse_release(void)
{
    if (g_drag.active) {
        osisession_pointer_joy(g_session, g_drag.port, 0);
        g_drag.active = FALSE;
    }
    if (g_pressed >= 0) {
        const int t = g_layout[g_pressed].target;
        g_pressed = -1;
        if (t >= 0)
            osisession_pointer_press(g_session, t, 0);
    }
    if (g_console) gtk_widget_queue_draw(g_console);
}

static void set_map_state(int state);
static void stop_capture(void)
{
    if (g_capture_timer) {
        g_source_remove(g_capture_timer);
        g_capture_timer = 0;
    }
    osisession_gamepad_capture_cancel(g_session);
}

static void say_bound(const char *what, const char *stolen)
{
    char msg[220];
    if (stolen[0])
        g_snprintf(msg, sizeof msg, "Bound %s (was %s)", what, stolen);
    else
        g_snprintf(msg, sizeof msg, "Bound %s", what);
    gtk_label_set_text(GTK_LABEL(g_map_hint), msg);
}

static void set_map_state(int state);

static gboolean capture_tick(gpointer d)
{
    int button;
    (void)d;
    if (g_map_state < 0) { g_capture_timer = 0; return G_SOURCE_REMOVE; }
    if (osisession_gamepad_capture_poll(g_session, &button)) {
        char stolen[128];
        osisession_binding_set_button(g_session, g_map_state, button, stolen, sizeof stolen);
        g_capture_timer = 0;
        set_map_state(-1);     /* stay armed: remapping several in a row is normal */
        say_bound(osi_pad_button_name(button), stolen);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void set_map_state(int state)
{
    g_map_state = state;
    gtk_widget_set_sensitive(g_clear_button, state >= 0);
    if (state == -2) {
        stop_capture();
        gtk_button_set_label(GTK_BUTTON(g_map_button), "Map");
        gtk_widget_remove_css_class(g_map_button, "osi-accent");
        gtk_label_set_text(GTK_LABEL(g_map_hint),
                           "Press keys and joysticks with the mouse. Map rebinds one.");
    } else if (state == -1) {
        stop_capture();
        gtk_button_set_label(GTK_BUTTON(g_map_button), "Done");
        gtk_widget_add_css_class(g_map_button, "osi-accent");
        gtk_label_set_text(GTK_LABEL(g_map_hint), "Click a key or joystick part to remap it");
    } else {
        char msg[160];
        mouse_release();
        g_snprintf(msg, sizeof msg, "Press a key or a gamepad button for %s (Esc cancels)",
                   osi_target_name(state));
        gtk_label_set_text(GTK_LABEL(g_map_hint), msg);
        osisession_gamepad_capture_begin(g_session);
        if (!g_capture_timer)
            g_capture_timer = g_timeout_add(50, capture_tick, NULL);
    }
    refresh_all();
}

/* The stick under a drag: the pointer's vector from the knob's centre. */
/* The stick under a drag: the pointer's vector from the base's centre. */
static void drag_follow(double x, double y)
{
    const unsigned stick = osisession_stick_from_vector((float)(x - g_drag.cx),
                                                        (float)(y - g_drag.cy), (float)g_drag.r);
    osisession_pointer_joy(g_session, g_drag.port, stick);
    gtk_widget_queue_draw(g_console);
}

static void on_console_begin(GtkGestureDrag *g, double x, double y, gpointer ud)
{
    const guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g));
    const int i = console_hit(x, y);
    const osi_control *c;
    (void)ud;

    if (i < 0 || button != GDK_BUTTON_PRIMARY)
        return;
    c = &g_layout[i];
    if (g_map_state != -2) {
        /* armed: picks (or changes) the target */
        if (c->target >= 0)
            set_map_state(c->target);
        return;
    }
    mouse_release();
    switch (c->kind) {
    case OSI_CTL_STICK:
        if (!stick_of(c->port, &g_drag.cx, &g_drag.cy, &g_drag.r))
            return;
        g_drag.active = TRUE;
        g_drag.port = c->port;
        drag_follow(x, y);
        break;
    case OSI_CTL_KEY:
    case OSI_CTL_LATCH:
    case OSI_CTL_BREAK:
    case OSI_CTL_JOY_DIR:
    case OSI_CTL_JOY_FIRE:
        if (c->target < 0)
            return;
        g_pressed = i;
        osisession_pointer_press(g_session, c->target, 1);
        break;
    default:
        return;
    }
    gtk_widget_queue_draw(g_console);
}

static void on_console_update(GtkGestureDrag *g, double ox, double oy, gpointer ud)
{
    double sx, sy;
    (void)ud;
    if (!g_drag.active) return;
    gtk_gesture_drag_get_start_point(g, &sx, &sy);
    drag_follow(sx + ox, sy + oy);
}

static void on_console_end(GtkGestureDrag *g, double ox, double oy, gpointer ud)
{
    (void)g; (void)ox; (void)oy; (void)ud;
    mouse_release();
}

static void on_console_cancel(GtkGesture *g, GdkEventSequence *seq, gpointer ud)
{
    (void)g; (void)seq; (void)ud;
    mouse_release();
}

/* Dragging off a held key lets it go. */
static void on_console_motion(GtkEventControllerMotion *c, double x, double y, gpointer ud)
{
    const int i = console_hit(x, y);
    (void)c; (void)ud;
    if (g_pressed >= 0 && i != g_pressed)
        mouse_release();
    if (i != g_hover) {
        g_hover = i;
        gtk_widget_queue_draw(g_console);
    }
}

static void on_console_leave(GtkEventControllerMotion *c, gpointer ud)
{
    (void)c; (void)ud;
    if (g_pressed >= 0)
        mouse_release();
    if (g_hover >= 0) {
        g_hover = -1;
        gtk_widget_queue_draw(g_console);
    }
}

static gboolean on_console_tooltip(GtkWidget *w, int x, int y, gboolean kbd, GtkTooltip *tip,
                                   gpointer ud)
{
    const int i = kbd ? -1 : console_hit(x, y);
    const osi_control *c;
    char text[300];
    (void)w; (void)ud;
    if (i < 0) return FALSE;
    c = &g_layout[i];
    if (c->target >= 0) {
        const osi_binding b = osisession_binding_get(g_session, c->target);
        char key[32] = "";
        if (b.keysym)
            osisession_keysym_name(b.keysym, key, sizeof key);
        g_snprintf(text, sizeof text, "%s\nKeyboard: %s    Gamepad: %s", osi_target_name(c->target),
                   key[0] ? key : "none",
                   b.button != OSI_PAD_BTN_NONE ? osi_pad_button_name(b.button) : "none");
    } else if (c->kind == OSI_CTL_STICK) {
        g_snprintf(text, sizeof text, "Drag from the centre to move the stick");
    } else {
        return FALSE;
    }
    gtk_tooltip_set_text(tip, text);
    return TRUE;
}

/* ---- refresh --------------------------------------------------------------------------- */

static void refresh_all(void)
{
    if (g_console) gtk_widget_queue_draw(g_console);
}

/* Every frame while the window is on screen: what the machine sees held,
 * painted in the accent. Redraws only when something changed. */
static gboolean frame_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer d)
{
    gboolean changed = FALSE;
    static int s_lock = -1;
    int i, lock;
    (void)clock; (void)d;

    for (i = 0; i < g_n_parts && i < MAX_PARTS; i++) {
        const osi_control *c = &g_layout[i];
        const gboolean on = c->target >= 0 && c->kind != OSI_CTL_STICK &&
                            osisession_target_held(g_session, c->target) != 0;
        if (on != g_lit[i]) {
            g_lit[i] = on;
            changed = TRUE;
        }
    }
    lock = osisession_shift_lock(g_session);
    if (lock != s_lock) {
        s_lock = lock;
        changed = TRUE;
    }
    /* the sticks' knobs follow the joystick targets */
    {
        static unsigned s_bits[2] = { ~0u, ~0u };
        int port;
        for (port = 0; port < OSI_PLAYERS; port++) {
            const unsigned b = stick_bits(port);
            if (b != s_bits[port]) {
                s_bits[port] = b;
                changed = TRUE;
            }
        }
    }
    if (changed)
        gtk_widget_queue_draw(widget);
    return G_SOURCE_CONTINUE;
}

/* ---- gamepads ------------------------------------------------------------- */

static void refresh_pad_ports(void)
{
    int i;
    for (i = 0; i < g_npad_rows; i++) {
        const int eff = osisession_gamepad_effective_port(g_session, i);
        char text[32];
        if (eff >= 0) g_snprintf(text, sizeof text, "drives joystick %d", eff + 1);
        else g_snprintf(text, sizeof text, "drives nothing");
        if (strcmp(gtk_label_get_text(GTK_LABEL(g_pad_eff[i])), text) != 0)
            gtk_label_set_text(GTK_LABEL(g_pad_eff[i]), text);
    }
}

static void on_assign_changed(GObject *o, GParamSpec *ps, gpointer user_data)
{
    const int idx = GPOINTER_TO_INT(user_data);
    const guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
    (void)ps;
    /* 0 = automatic (connection order), 1-2 = that joystick */
    osisession_gamepad_assign(g_session, idx, sel == 0 ? -1 : (int)sel - 1);
    refresh_pad_ports();
}

/* Rebuilt whenever a pad comes or goes (the session's generation counter):
 * one row per pad, its name, the player it drives and the one it is set to.
 * The area is PAD_ROWS rows tall whatever is plugged in (more pads scroll),
 * so the window never changes size. */
static void refresh_pads(void)
{
    static const char *const choices[] = { "Automatic", "Joystick 1", "Joystick 2", NULL };
    GtkWidget *child;
    int n, i;

    while ((child = gtk_widget_get_first_child(g_pad_box)) != NULL)
        gtk_box_remove(GTK_BOX(g_pad_box), child);
    g_npad_rows = 0;

    n = osisession_gamepad_count(g_session);
    if (n == 0) {
        GtkWidget *none = gtk_label_new("No gamepads connected");
        gtk_widget_add_css_class(none, "dim-label");
        gtk_label_set_xalign(GTK_LABEL(none), 0);
        gtk_widget_set_size_request(none, -1, PAD_ROW_H);
        gtk_widget_set_tooltip_text(none, "Plug one in: it is picked up as it appears");
        gtk_box_append(GTK_BOX(g_pad_box), none);
        return;
    }
    for (i = 0; i < n && i < MAX_PADS; i++) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *name, *drop, *eff;
        char text[128];
        const int assign = osisession_gamepad_assignment(g_session, i);

        osisession_gamepad_name(g_session, i, text, sizeof text);
        gtk_widget_set_size_request(row, -1, PAD_ROW_H);
        name = gtk_label_new(text);
        gtk_widget_set_hexpand(name, TRUE);
        gtk_label_set_xalign(GTK_LABEL(name), 0);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(name), 1);
        gtk_widget_set_tooltip_text(name, text);
        eff = gtk_label_new("");
        gtk_widget_add_css_class(eff, "dim-label");
        drop = gtk_drop_down_new_from_strings(choices);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(drop),
                                   assign < 0 || assign > 1 ? 0 : (guint)assign + 1);
        gtk_widget_set_focus_on_click(drop, FALSE);
        gtk_widget_set_valign(drop, GTK_ALIGN_CENTER);
        g_signal_connect(drop, "notify::selected", G_CALLBACK(on_assign_changed),
                         GINT_TO_POINTER(i));
        gtk_box_append(GTK_BOX(row), name);
        gtk_box_append(GTK_BOX(row), eff);
        gtk_box_append(GTK_BOX(row), drop);
        gtk_box_append(GTK_BOX(g_pad_box), row);
        g_pad_eff[g_npad_rows++] = eff;
    }
    refresh_pad_ports();
}

/* The pad rows (hot plug, automatic assignment changes) and the machine's
 * name. */
static gboolean info_tick(gpointer d)
{
    unsigned gen;
    (void)d;
    if (!g_window || !gtk_widget_get_visible(g_window)) return G_SOURCE_CONTINUE;

    gen = osisession_gamepad_generation(g_session);
    if (gen != g_pad_generation) {
        g_pad_generation = gen;
        refresh_pads();
    } else {
        refresh_pad_ports();
    }
    if (machine_now() != g_machine) {
        g_machine = machine_now();
        adw_window_title_set_subtitle(g_title, osi_machine_name(g_machine));
    }
    return G_SOURCE_CONTINUE;
}

/* ---- keyboard ------------------------------------------------------------- */

static gboolean on_key(guint keyval, guint code, GdkModifierType st, gboolean down)
{
    /* an open popover has the arrows and Return */
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(g_window));
    if (focus && gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER))
        return FALSE;

    if (g_swallow_code && code == g_swallow_code) {
        if (!down) g_swallow_code = 0;
        return TRUE;
    }
    /* The window's own keys and the shortcuts are never Map's. */
    if (g_map_state != -2 && keyval != GDK_KEY_F9 && keyval != GDK_KEY_F11 &&
        keyval != GDK_KEY_F12 && !(st & GDK_CONTROL_MASK)) {
        guint32 keysym;
        char stolen[128], name[32];
        if (!down) return TRUE;
        if (keyval == GDK_KEY_Escape) {
            g_swallow_code = code;
            set_map_state(g_map_state >= 0 ? -1 : -2);
            return TRUE;
        }
        if (g_map_state < 0)
            return TRUE;          /* armed, no target yet: typing is not typed */
        keysym = code >= 8 ? osisession_keysym_from_evdev(code - 8) : 0;
        if (!keysym) keysym = gdk_keyval_to_lower(keyval);
        osisession_binding_set_key(g_session, g_map_state, keysym, stolen, sizeof stolen);
        osisession_keysym_name(keysym, name, sizeof name);
        g_swallow_code = code;
        set_map_state(-1);        /* stay armed: remapping several in a row is normal */
        say_bound(name, stolen);
        return TRUE;
    }
    /* Otherwise exactly what the main window does with it. */
    if (!g_parent) return FALSE;
    return osi_window_key(OSI_WINDOW(g_parent), keyval, code, st, down);
}

static gboolean on_key_pressed(GtkEventControllerKey *c, guint keyval,
                               guint code, GdkModifierType st, gpointer d)
{
    (void)c; (void)d;
    return on_key(keyval, code, st, TRUE);
}

static void on_key_released(GtkEventControllerKey *c, guint keyval,
                            guint code, GdkModifierType st, gpointer d)
{
    (void)c; (void)d;
    on_key(keyval, code, st, FALSE);
}

/* Keys typed here went through the main window, so a key held into a focus
 * change must be let go there too (and the mouse's, here). */
static void on_focus_leave(GtkEventControllerFocus *c, gpointer d)
{
    (void)c; (void)d;
    mouse_release();
    if (g_parent)
        osi_window_release_keys(OSI_WINDOW(g_parent));
    g_swallow_code = 0;     /* its release went elsewhere */
}

static void on_active_changed(GObject *o, GParamSpec *ps, gpointer d)
{
    (void)ps; (void)d;
    if (!gtk_window_is_active(GTK_WINDOW(o)))
        mouse_release();
}

/* ---- the window ----------------------------------------------------------- */

static void on_map_clicked(GtkButton *b, gpointer d)
{
    (void)b; (void)d;
    set_map_state(g_map_state == -2 ? -1 : -2);
}

static void on_defaults_clicked(GtkButton *b, gpointer d)
{
    (void)b; (void)d;
    osisession_bindings_reset(g_session);
    gtk_label_set_text(GTK_LABEL(g_map_hint), "Bindings back to their defaults");
    refresh_all();
}

/* Takes the picked control's key and gamepad button away. */
static void on_clear_clicked(GtkButton *b, gpointer d)
{
    char stolen[16];
    (void)b; (void)d;
    if (g_map_state < 0) return;
    osisession_binding_set_key(g_session, g_map_state, 0, stolen, sizeof stolen);
    osisession_binding_set_button(g_session, g_map_state, OSI_PAD_BTN_NONE, stolen, sizeof stolen);
    gtk_label_set_text(GTK_LABEL(g_map_hint), "Cleared. Press a key or a gamepad button to bind it again");
    refresh_all();
}

static void on_show_bindings(GtkCheckButton *b, gpointer d)
{
    (void)d;
    osisession_set_int(g_session, "controllers_show_bindings",
                       gtk_check_button_get_active(b) ? 1 : 0);
    refresh_all();
}

static void hide_window(void)
{
    set_map_state(-2);
    mouse_release();
    g_swallow_code = 0;
    gtk_widget_set_visible(g_window, FALSE);
}

static gboolean on_close(GtkWindow *w, gpointer d)
{
    (void)w; (void)d;
    hide_window();
    return TRUE;
}

/* The pad line's timer runs only while the window is on screen: closing only
 * hides it, and a hidden window has nobody to update. (The per-frame tick
 * stops by itself while the console is unmapped.) */
static void on_window_map(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    if (!g_info_timer) g_info_timer = g_timeout_add(250, info_tick, NULL);
    info_tick(NULL);
}

static void on_window_unmap(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    if (g_info_timer) g_source_remove(g_info_timer);
    g_info_timer = 0;
}

static void on_destroy(GtkWidget *w, gpointer d)
{
    (void)w; (void)d;
    if (g_capture_timer) g_source_remove(g_capture_timer);
    if (g_info_timer) g_source_remove(g_info_timer);
    g_capture_timer = g_info_timer = 0;
    g_console = NULL;
    g_window = NULL;
    g_pad_box = NULL;
    g_npad_rows = 0;
    g_machine = -1;
    g_map_state = -2;
    g_hover = g_pressed = -1;
    g_drag.active = FALSE;
}

static void build_window(GtkWindow *parent)
{
    GtkWidget *root, *maprow, *toolbar, *header, *defaults, *padscroll;
    GtkEventController *keys, *focus, *motion;
    GtkGesture *drag;

    osi_install_accent_css();
    g_layout = osisession_controls_layout(machine_now(), &g_n_parts, &g_lw, &g_lh);
    if (g_n_parts > MAX_PARTS) g_n_parts = MAX_PARTS;
    memset(g_lit, 0, sizeof g_lit);
        g_hover = g_pressed = -1;

    g_window = adw_window_new();
    gtk_window_set_title(GTK_WINDOW(g_window), "Controllers");
    if (parent) {
        gtk_window_set_transient_for(GTK_WINDOW(g_window), parent);
        /* Same app-id as the main window, so the shell groups and icons it. */
        gtk_window_set_application(GTK_WINDOW(g_window), gtk_window_get_application(parent));
    }
    gtk_window_set_destroy_with_parent(GTK_WINDOW(g_window), TRUE);
    /* min == max: Wayland compositors float it */
    gtk_window_set_resizable(GTK_WINDOW(g_window), FALSE);
    g_signal_connect(g_window, "close-request", G_CALLBACK(on_close), NULL);
    g_signal_connect(g_window, "destroy", G_CALLBACK(on_destroy), NULL);
    g_signal_connect(g_window, "notify::is-active", G_CALLBACK(on_active_changed), NULL);

    /* the console */
    g_console = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(g_console), console_width());
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(g_console), console_height());
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(g_console), draw_console, NULL, NULL);
    gtk_widget_set_halign(g_console, GTK_ALIGN_CENTER);
    /* Not focusable: clicking a control must not steal focus. */
    gtk_widget_set_focusable(g_console, FALSE);
    gtk_widget_set_has_tooltip(g_console, TRUE);
    g_signal_connect(g_console, "query-tooltip", G_CALLBACK(on_console_tooltip), NULL);
    drag = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), 0);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(on_console_begin), NULL);
    g_signal_connect(drag, "drag-update", G_CALLBACK(on_console_update), NULL);
    g_signal_connect(drag, "drag-end", G_CALLBACK(on_console_end), NULL);
    g_signal_connect(drag, "cancel", G_CALLBACK(on_console_cancel), NULL);
    gtk_widget_add_controller(g_console, GTK_EVENT_CONTROLLER(drag));
    motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(on_console_motion), NULL);
    g_signal_connect(motion, "leave", G_CALLBACK(on_console_leave), NULL);
    gtk_widget_add_controller(g_console, motion);
    gtk_widget_add_tick_callback(g_console, frame_tick, NULL, NULL);

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);
    gtk_box_append(GTK_BOX(root), g_console);

    /* the pad rows: a fixed-height area, so the window never resizes */
    g_pad_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, PAD_GAP);
    padscroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(padscroll), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(padscroll), FALSE);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(padscroll),
        PAD_ROWS * PAD_ROW_H + (PAD_ROWS - 1) * PAD_GAP);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(padscroll),
        PAD_ROWS * PAD_ROW_H + (PAD_ROWS - 1) * PAD_GAP);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(padscroll), g_pad_box);
    gtk_box_append(GTK_BOX(root), padscroll);
    g_pad_generation = (unsigned)-1;
    refresh_pads();

    maprow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    g_map_button = gtk_button_new_with_label("Map");
    gtk_widget_set_size_request(g_map_button, 72, -1);
    gtk_widget_set_focus_on_click(g_map_button, FALSE);
    g_signal_connect(g_map_button, "clicked", G_CALLBACK(on_map_clicked), NULL);
    g_clear_button = gtk_button_new_with_label("Clear");
    gtk_widget_set_focus_on_click(g_clear_button, FALSE);
    gtk_widget_set_tooltip_text(g_clear_button, "Take the picked control's key and gamepad button away");
    g_signal_connect(g_clear_button, "clicked", G_CALLBACK(on_clear_clicked), NULL);
    defaults = gtk_button_new_with_label("Defaults");
    gtk_widget_set_focus_on_click(defaults, FALSE);
    g_signal_connect(defaults, "clicked", G_CALLBACK(on_defaults_clicked), NULL);
    g_show_bindings = gtk_check_button_new_with_label("Show bindings");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(g_show_bindings),
        show_bindings_saved());
    gtk_widget_set_focus_on_click(g_show_bindings, FALSE);
    g_signal_connect(g_show_bindings, "toggled", G_CALLBACK(on_show_bindings), NULL);
    gtk_box_append(GTK_BOX(maprow), g_map_button);
    gtk_box_append(GTK_BOX(maprow), g_clear_button);
    gtk_box_append(GTK_BOX(maprow), defaults);
    gtk_box_append(GTK_BOX(maprow), g_show_bindings);
    gtk_box_append(GTK_BOX(root), maprow);

    g_map_hint = gtk_label_new("");
    gtk_widget_add_css_class(g_map_hint, "dim-label");
    gtk_widget_set_hexpand(g_map_hint, TRUE);
    gtk_label_set_xalign(GTK_LABEL(g_map_hint), 0);
    /* a long hint ("Press a key or a gamepad button for Player 1: Right")
     * must not widen the window */
    gtk_label_set_ellipsize(GTK_LABEL(g_map_hint), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(g_map_hint), 1);
    gtk_box_append(GTK_BOX(root), g_map_hint);

    header = adw_header_bar_new();
    g_title = ADW_WINDOW_TITLE(adw_window_title_new("Controllers", ""));
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), GTK_WIDGET(g_title));
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), osi_help_button("controllers"));
    osi_help_set_context(GTK_WINDOW(g_window), "controllers");
    toolbar = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), root);
    adw_window_set_content(ADW_WINDOW(g_window), toolbar);

    keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), NULL);
    g_signal_connect(keys, "key-released", G_CALLBACK(on_key_released), NULL);
    gtk_widget_add_controller(g_window, keys);

    focus = gtk_event_controller_focus_new();
    g_signal_connect(focus, "leave", G_CALLBACK(on_focus_leave), NULL);
    gtk_widget_add_controller(g_window, focus);

    g_machine = -1;
    set_map_state(-2);
    g_signal_connect(g_window, "map", G_CALLBACK(on_window_map), NULL);
    g_signal_connect(g_window, "unmap", G_CALLBACK(on_window_unmap), NULL);
}

static void ensure_window(GtkWindow *parent, osisession *session)
{
    g_session = session;
    if (parent)
        g_parent = parent;
    if (!g_window)
        build_window(g_parent);
}

void osi_controllers_show(GtkWindow *parent, osisession *session)
{
    ensure_window(parent, session);
    gtk_window_present(GTK_WINDOW(g_window));
}

void osi_controllers_toggle(GtkWindow *parent, osisession *session)
{
    ensure_window(parent, session);
    if (gtk_widget_get_visible(g_window))
        hide_window();
    else
        gtk_window_present(GTK_WINDOW(g_window));
}

gboolean osi_controllers_visible(void)
{
    return g_window && gtk_widget_get_visible(g_window);
}

