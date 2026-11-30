/*
 * The Preferences dialog: a programmatic AdwPreferencesDialog, no .ui file.
 *
 * Pages: Machine, Display & Audio, Input, FujiNet, named as Help's contexts
 * ("prefs/Machine", "prefs/Display", "prefs/Input", "prefs/FujiNet"). The
 * volume, the aspect, smooth scaling and the key mode apply LIVE. Everything
 * else is read when the machine powers up; those rows mark the dialog dirty,
 * and closing it power-cycles the session once (osisession_restart).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "prefs.h"

#include "controllers/controllers_window.h"
#include "fujilog.h"
#include "help/help_window.h"
#include "window.h"

#include <string.h>

#define MAX_PAD_ROWS 8

typedef struct {
    OsiWindow *window;
    osisession *session;
    void (*restart)(OsiWindow *window);
    gboolean dirty;
    gboolean syncing;           /* a row is being set back: not a change */
    AdwDialog *dialog;
    GtkWidget *pad_group;
    GtkWidget *pad_rows[MAX_PAD_ROWS + 1];
    int pad_row_count;
    unsigned pad_generation;
    guint pad_timer;
    GtkWidget *row630;          /* Series II only */
    GtkWidget *rowdac;          /* Series I only */
} PrefsState;

/* What a row does when it changes. */
enum {
    ROW_RESTART = -1,   /* read at power-up: power-cycle on close */
    ROW_KEYMODE = -2,   /* live */
    ROW_ASPECT = -3,    /* live */
    ROW_SMOOTH = -4,    /* live */
    ROW_MACHINE = -5,   /* read at power-up */
};

typedef struct {
    PrefsState *state;
    const char *key;
    int def;
    int kind;
} RowBinding;

static void binding_free(gpointer p, GClosure *closure)
{
    (void)closure;
    g_free(p);
}

static RowBinding *binding_new(PrefsState *state, const char *key, int def, int kind)
{
    RowBinding *b = g_new0(RowBinding, 1);
    b->state = state;
    b->key = key;
    b->def = def;
    b->kind = kind;
    return b;
}

static const char *aspect_name(int i)
{
    static const char *const names[] = { "TV shape", "Square dots", NULL };
    return (i >= 0 && i < 2) ? names[i] : NULL;
}

static const char *keymode_name(int i)
{
    static const char *const names[] = { "Typing", "Positional", NULL };
    return (i >= 0 && i < 2) ? names[i] : NULL;
}

static const char *ram_name(int i)
{
    static const char *const names[] = { "4K", "8K", NULL };
    return (i >= 0 && i < 2) ? names[i] : NULL;
}

static const char *area_name(int i)
{
    return i >= 0 && i < OSI_AREA_COUNT ? osi_area_name(i) : NULL;
}

static const char *phosphor_name(int i)
{
    return i >= 0 && i < OSI_PHOSPHOR_COUNT ? osi_phosphor_name(i) : NULL;
}

static const char *machine_name(int i)
{
    return i >= 0 && i < OSI_MACHINE_COUNT ? osi_machine_name(i) : NULL;
}

/* The machines' names are long: the popup's items show them whole. */
static void name_item_setup(GtkSignalListItemFactory *f, GtkListItem *li, gpointer ud)
{
    GtkWidget *l = gtk_label_new(NULL);
    (void)f; (void)ud;
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_widget_set_margin_top(l, 6);
    gtk_widget_set_margin_bottom(l, 6);
    gtk_widget_set_margin_start(l, 6);
    gtk_widget_set_margin_end(l, 18);
    gtk_list_item_set_child(li, l);
}

static void name_item_bind(GtkSignalListItemFactory *f, GtkListItem *li, gpointer ud)
{
    GtkStringObject *o = gtk_list_item_get_item(li);
    (void)f; (void)ud;
    gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(li)),
                       o ? gtk_string_object_get_string(o) : "");
}

static GtkWidget *info_row(const char *title, const char *subtitle)
{
    GtkWidget *row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    if (subtitle)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    return row;
}

static void machine_sync(PrefsState *state);

/* ---- generic rows ------------------------------------------------------------ */

static void combo_changed(GObject *row, GParamSpec *pspec, gpointer user_data)
{
    RowBinding *b = user_data;
    int sel = (int)adw_combo_row_get_selected(ADW_COMBO_ROW(row));
    (void)pspec;
    if (b->state->syncing)
        return;
    if (b->kind == ROW_ASPECT) {
        osisession_set_int(b->state->session, b->key, sel);
        osi_window_apply_aspect(b->state->window, sel);
        return;
    }
    if (b->kind == ROW_KEYMODE) {
        osisession_set_int(b->state->session, b->key, sel);
        osisession_set_key_mode(b->state->session, sel);
        return;
    }
    if (strcmp(b->key, "ram_kb") == 0)
        sel = sel ? 8 : 4;
    if (osisession_get_int(b->state->session, b->key, b->def) == sel)
        return;
    osisession_set_int(b->state->session, b->key, sel);
    b->state->dirty = TRUE;
    if (b->kind == ROW_MACHINE)
        machine_sync(b->state);
}

static void switch_changed(GObject *row, GParamSpec *pspec, gpointer user_data)
{
    RowBinding *b = user_data;
    int on = adw_switch_row_get_active(ADW_SWITCH_ROW(row)) ? 1 : 0;
    (void)pspec;
    if (osisession_get_int(b->state->session, b->key, b->def) == on)
        return;
    osisession_set_int(b->state->session, b->key, on);
    if (b->kind == ROW_SMOOTH)
        osi_window_apply_smooth(b->state->window, on != 0);
    else
        b->state->dirty = TRUE;
}

static void volume_changed(GtkRange *range, gpointer user_data)
{
    PrefsState *state = user_data;
    osisession_set_volume(state->session, (int)gtk_range_get_value(range));
}

static GtkWidget *combo_row(PrefsState *state, const char *title,
                            const char *subtitle, const char *key, int def,
                            const char *(*name_fn)(int), int kind)
{
    GtkWidget *row = adw_combo_row_new();
    GtkStringList *model = gtk_string_list_new(NULL);
    int i;

    for (i = 0; name_fn(i); i++)
        gtk_string_list_append(model, name_fn(i));
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    if (subtitle)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(model));
    adw_combo_row_set_selected(ADW_COMBO_ROW(row),
        strcmp(key, "ram_kb") == 0
            ? (osisession_get_int(state->session, key, def) >= 8 ? 1u : 0u)
            : (guint)osisession_get_int(state->session, key, def));
    g_signal_connect_data(row, "notify::selected", G_CALLBACK(combo_changed),
                          binding_new(state, key, def, kind), binding_free, 0);
    g_object_unref(model);
    return row;
}

static GtkWidget *switch_row(PrefsState *state, const char *title,
                             const char *subtitle, const char *key, int def,
                             int kind)
{
    GtkWidget *row = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    if (subtitle)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    adw_switch_row_set_active(ADW_SWITCH_ROW(row),
                              osisession_get_int(state->session, key, def));
    g_signal_connect_data(row, "notify::active", G_CALLBACK(switch_changed),
                          binding_new(state, key, def, kind), binding_free, 0);
    return row;
}

#define EXTERNAL_PLACEHOLDER "127.0.0.1:11528"

/* The address field: valid text (or none, meaning 127.0.0.1:11528) is saved
 * and marks the machine dirty; anything else is flagged and not saved. */
static void addr_changed(GtkEditable *entry, gpointer user_data)
{
    PrefsState *state = user_data;
    const char *text = gtk_editable_get_text(entry);
    char host[64];
    int port;

    if (osisession_parse_hostport(text, host, sizeof host, &port) != 0) {
        gtk_widget_add_css_class(GTK_WIDGET(entry), "error");
        return;
    }
    gtk_widget_remove_css_class(GTK_WIDGET(entry), "error");
    if (g_strcmp0(osisession_get_str(state->session, "fujinet_external_addr", ""),
                  text) == 0)
        return;
    osisession_set_str(state->session, "fujinet_external_addr", text);
    state->dirty = TRUE;
}

static void external_toggled(GObject *row, GParamSpec *pspec, gpointer user_data)
{
    gtk_widget_set_sensitive(GTK_WIDGET(user_data),
                             adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
    (void)pspec;
}

/* ---- gamepads: one row per pad, with the stick it drives ------------------ */

static void pad_assign_changed(GObject *row, GParamSpec *pspec, gpointer user_data)
{
    PrefsState *state = user_data;
    int idx = GPOINTER_TO_INT(g_object_get_data(row, "pad-index"));
    int sel = (int)adw_combo_row_get_selected(ADW_COMBO_ROW(row));
    (void)pspec;
    osisession_gamepad_assign(state->session, idx, sel - 1);
}

static void rebuild_pad_rows(PrefsState *state)
{
    static const char *const choices[] = { "Automatic", "Joystick 1", "Joystick 2", NULL };
    int i, n = osisession_gamepad_count(state->session);
    char name[128], sub[64];

    for (i = 0; i < state->pad_row_count; i++)
        adw_preferences_group_remove(ADW_PREFERENCES_GROUP(state->pad_group), state->pad_rows[i]);
    state->pad_row_count = 0;

    if (n == 0) {
        GtkWidget *row = info_row("No gamepads connected",
                                  "Plug one in: it is picked up as it appears");
        adw_preferences_group_add(ADW_PREFERENCES_GROUP(state->pad_group), row);
        state->pad_rows[state->pad_row_count++] = row;
        return;
    }
    for (i = 0; i < n && i < MAX_PAD_ROWS; i++) {
        GtkWidget *row = adw_combo_row_new();
        GtkStringList *model = gtk_string_list_new(choices);
        int eff = osisession_gamepad_effective_port(state->session, i);
        osisession_gamepad_name(state->session, i, name, sizeof name);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), name);
        if (eff >= 0)
            g_snprintf(sub, sizeof sub, "Driving joystick %d", eff + 1);
        else
            g_snprintf(sub, sizeof sub, "Driving nothing");
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), sub);
        adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(model));
        adw_combo_row_set_selected(ADW_COMBO_ROW(row),
            (guint)(osisession_gamepad_assignment(state->session, i) + 1));
        g_object_set_data(G_OBJECT(row), "pad-index", GINT_TO_POINTER(i));
        g_signal_connect(row, "notify::selected", G_CALLBACK(pad_assign_changed), state);
        adw_preferences_group_add(ADW_PREFERENCES_GROUP(state->pad_group), row);
        state->pad_rows[state->pad_row_count++] = row;
        g_object_unref(model);
    }
}

static gboolean pad_tick(gpointer user_data)
{
    PrefsState *state = user_data;
    unsigned gen = osisession_gamepad_generation(state->session);
    if (gen != state->pad_generation) {
        state->pad_generation = gen;
        rebuild_pad_rows(state);
    }
    return G_SOURCE_CONTINUE;
}

/* ---- FujiNet ------------------------------------------------------------------ */

static void on_open_webui(GtkButton *b, gpointer user_data)
{
    PrefsState *state = user_data;
    (void)b;
    if (!osisession_fujinet_running(state->session)) {
        adw_preferences_dialog_add_toast(ADW_PREFERENCES_DIALOG(state->dialog),
                                         adw_toast_new(osisession_fujinet_external(state->session)
                                                       ? "FujiNet is external: use its own web UI"
                                                       : "FujiNet is not running"));
        return;
    }
    osi_fujiconfig_show(GTK_WINDOW(state->window), state->session);
}

/* ---- the Machine page --------------------------------------------------------- */

/* Model 630 is a Series II board's; the DAC on the keyboard port a Series I's. */
static void machine_sync(PrefsState *state)
{
    const int m = osisession_get_int(state->session, "machine", OSI_MACHINE_C1P_SERIES2);
    gtk_widget_set_sensitive(state->row630, m == OSI_MACHINE_C1P_SERIES2);
    gtk_widget_set_sensitive(state->rowdac, m == OSI_MACHINE_C1P_SERIES1);
}

static void build_roms_group(PrefsState *state, AdwPreferencesPage *page)
{
    AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    int i;

    (void)state;
    adw_preferences_group_set_title(group, "Built-in ROMs");
    adw_preferences_group_set_description(group,
        "The C1P's ROMs are inside the app; there is nothing to import.");
    for (i = 0; i < osisession_rom_item_count(); i++) {
        const osi_rom_item *it = osisession_rom_item(i);
        GtkWidget *r = adw_action_row_new();
        char sub[240];

        g_snprintf(sub, sizeof sub, "%s \xc2\xb7 %s \xc2\xb7 %u bytes \xc2\xb7 CRC-32 %08X",
                   it->file, it->where, it->size, it->crc);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), it->name);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(r), sub);
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(r), FALSE);
        adw_preferences_group_add(group, r);
    }
    adw_preferences_page_add(page, group);
}

/* ---- the bindings, listed (edited in the Controllers window's Map mode) ------ */

static void build_bindings_group(PrefsState *state, AdwPreferencesPage *page)
{
    AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    GtkWidget *exp = adw_expander_row_new();
    int t;

    adw_preferences_group_set_title(group, "Bindings");
    adw_preferences_group_set_description(group,
        "Every control's key and gamepad button. Change them in the Controllers "
        "window (F9): Map, click a control, press the key or button; Clear and "
        "Defaults are there too.");
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(exp), "All bindings");
    adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(exp), "Key \xc2\xb7 gamepad button");
    for (t = 0; t < OSI_TARGET_COUNT; t++) {
        osi_binding b;
        GtkWidget *r;
        char key[48] = "none", sub[128];
        const char *btn;

        if (!osi_target_valid(t))
            continue;
        b = osisession_binding_get(state->session, t);
        if (b.keysym)
            osisession_keysym_name(b.keysym, key, sizeof key);
        btn = b.button != OSI_PAD_BTN_NONE ? osi_pad_button_name(b.button) : "none";
        g_snprintf(sub, sizeof sub, "%s \xc2\xb7 %s", key, btn ? btn : "none");
        r = adw_action_row_new();
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(r), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), osi_target_name(t));
        adw_action_row_set_subtitle(ADW_ACTION_ROW(r), sub);
        adw_expander_row_add_row(ADW_EXPANDER_ROW(exp), r);
    }
    adw_preferences_group_add(group, exp);
    adw_preferences_page_add(page, group);
}

/* ---- the dialog -------------------------------------------------------------- */

static void prefs_closed(AdwDialog *dialog, gpointer user_data)
{
    PrefsState *state = user_data;
    g_object_set_data(G_OBJECT(dialog), "prefs-state", NULL);
    if (state->pad_timer) g_source_remove(state->pad_timer);
    state->pad_timer = 0;
    osisession_settings_flush(state->session);
    if (state->dirty && state->restart)
        state->restart(state->window);
    g_free(state);
}

/* name is Help's context suffix ("prefs/<name>") and the page's name. */
static AdwPreferencesPage *new_page(const char *title, const char *name, const char *icon)
{
    AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
    adw_preferences_page_set_title(page, title);
    adw_preferences_page_set_name(page, name);
    adw_preferences_page_set_icon_name(page, icon);
    return page;
}

/* A group; the first on a page carries the page's Help button. */
static AdwPreferencesGroup *new_group(AdwPreferencesPage *page, const char *title,
                                      const char *description)
{
    AdwPreferencesGroup *g = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(g, title);
    if (description)
        adw_preferences_group_set_description(g, description);
    if (!g_object_get_data(G_OBJECT(page), "osi-help-done")) {
        char ctx[64];
        g_snprintf(ctx, sizeof ctx, "prefs/%s", adw_preferences_page_get_name(page));
        adw_preferences_group_set_header_suffix(g, osi_help_button(ctx));
        g_object_set_data(G_OBJECT(page), "osi-help-done", GINT_TO_POINTER(1));
    }
    adw_preferences_page_add(page, g);
    return g;
}

static void on_open_controllers(GtkButton *b, gpointer user_data)
{
    PrefsState *state = user_data;
    (void)b;
    osi_controllers_show(GTK_WINDOW(state->window), state->session);
}

static void on_reset_controls(GtkButton *b, gpointer user_data)
{
    PrefsState *state = user_data;
    (void)b;
    osisession_bindings_reset(state->session);
    adw_preferences_dialog_add_toast(ADW_PREFERENCES_DIALOG(state->dialog),
                                     adw_toast_new("Controls back to their defaults"));
}

void osi_prefs_show(OsiWindow *parent, osisession *session,
                    void (*restart)(OsiWindow *parent))
{
    PrefsState *state = g_new0(PrefsState, 1);
    AdwPreferencesDialog *dialog = ADW_PREFERENCES_DIALOG(adw_preferences_dialog_new());
    AdwPreferencesPage *machine = new_page("Machine", "Machine", "applications-games-symbolic");
    AdwPreferencesPage *video = new_page("Display & Audio", "Display", "video-display-symbolic");
    AdwPreferencesPage *input = new_page("Input", "Input", "input-gaming-symbolic");
    AdwPreferencesPage *net = new_page("FujiNet", "FujiNet", "network-wireless-symbolic");
    AdwPreferencesGroup *group, *external_group;
    GtkWidget *external, *addr, *row;

    state->window = parent;
    state->session = session;
    state->restart = restart;
    state->dialog = ADW_DIALOG(dialog);
    g_object_set_data(G_OBJECT(dialog), "prefs-state", state);

    adw_dialog_set_title(ADW_DIALOG(dialog), "Preferences");
    adw_dialog_set_content_width(ADW_DIALOG(dialog), 640);

    /* ---- the machine: applied by a power cycle when the dialog closes */
    group = new_group(machine, "Challenger 1P",
        "Applied when Preferences closes, with a power cycle.");
    {
        GtkWidget *mrow = combo_row(state, "Machine", NULL,
                  "machine", OSI_MACHINE_C1P_SERIES2, machine_name, ROW_MACHINE);
        /* the machines' names are longer than the row's suffix */
        guint sel = adw_combo_row_get_selected(ADW_COMBO_ROW(mrow));
        GtkListItemFactory *items = gtk_signal_list_item_factory_new();
        state->syncing = TRUE;
        adw_combo_row_set_use_subtitle(ADW_COMBO_ROW(mrow), TRUE);
        g_signal_connect(items, "setup", G_CALLBACK(name_item_setup), NULL);
        g_signal_connect(items, "bind", G_CALLBACK(name_item_bind), NULL);
        adw_combo_row_set_factory(ADW_COMBO_ROW(mrow), items);
        g_object_unref(items);
        /* the subtitle follows a change of selection: make one and undo it */
        adw_combo_row_set_selected(ADW_COMBO_ROW(mrow), (sel + 1) % OSI_MACHINE_COUNT);
        adw_combo_row_set_selected(ADW_COMBO_ROW(mrow), sel);
        state->syncing = FALSE;
        adw_preferences_group_add(group, mrow);
    }
    adw_preferences_group_add(group,
        combo_row(state, "RAM", "The 600 board's own memory", "ram_kb", 8, ram_name,
                  ROW_RESTART));
    adw_preferences_group_add(group,
        switch_row(state, "1.97 MHz speed-up", "Run the CPU at twice the stock 0.98 MHz",
                   "cpu_fast", 0, ROW_RESTART));
    adw_preferences_group_add(group,
        switch_row(state, "BASIC with the garbage-collection fix",
                   "The fixed $B000 BASIC ROM", "basic_fixed", 0, ROW_RESTART));
    state->row630 = switch_row(state, "Model 630 colour/I/O expander",
                               "Colour, and the 630's tone generator (Series II only)",
                               "has630", 0, ROW_RESTART);
    adw_preferences_group_add(group, state->row630);
    state->rowdac = switch_row(state, "Series I sound on the keyboard port",
                               "Hear the 4-bit DAC the Series I has there (Series I only)",
                               "series1_dac", 0, ROW_RESTART);
    adw_preferences_group_add(group, state->rowdac);
    machine_sync(state);

    group = new_group(machine, "FujiNet card",
        "The card on J1: its DIP switches and what the ROM is told at power-on.");
    adw_preferences_group_add(group,
        switch_row(state, "FujiNet card on J1", NULL, "card", 1, ROW_RESTART));
    adw_preferences_group_add(group,
        switch_row(state, "Card RAM, 24K", "DIP switch: the card's RAM at $2000-$7FFF",
                   "card_ram", 1, ROW_RESTART));
    adw_preferences_group_add(group,
        switch_row(state, "Card floppy, drives A and B", "DIP switch: the 610-style "
                   "floppy controller", "card_floppy", 1, ROW_RESTART));
    adw_preferences_group_add(group,
        switch_row(state, "Boot FujiNet at power-on (answer D)", "Types D at the "
                   "D/C/W/M? prompt", "boot_fujinet", 1, ROW_RESTART));
    build_roms_group(state, machine);
    adw_preferences_dialog_add(dialog, machine);

    /* ---- the picture and sound */
    group = new_group(video, "Display",
        "The display area and the phosphor are applied when Preferences closes "
        "(the picture may change size); the shape and smoothing apply now.");
    adw_preferences_group_add(group,
        combo_row(state, "Display area", "TV: what the C1P's TV shows; SB3: the "
                  "Superboard III's 32 x 28; Full: the whole screen memory",
                  "display_area", OSI_AREA_TV, area_name, ROW_RESTART));
    adw_preferences_group_add(group,
        combo_row(state, "Phosphor", "The monochrome colour, when no 630 colour is on",
                  "phosphor", OSI_PHOSPHOR_WHITE, phosphor_name, ROW_RESTART));
    adw_preferences_group_add(group,
        combo_row(state, "Aspect", "The picture's shape: a TV's, or square dots",
                  "aspect", 0, aspect_name, ROW_ASPECT));
    adw_preferences_group_add(group,
        switch_row(state, "Smooth scaling", "Blend the pixels when the picture is "
                   "scaled, instead of keeping them sharp", "smooth", 0, ROW_SMOOTH));

    group = new_group(video, "Audio", NULL);
    adw_preferences_group_add(group,
        switch_row(state, "Enable audio", "Open the system audio device "
                   "(applied when Preferences closes)", "enable_audio", 1, ROW_RESTART));
    row = adw_action_row_new();
    {
        GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 5);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "Volume");
        gtk_range_set_value(GTK_RANGE(scale), osisession_get_int(session, "volume", 100));
        gtk_widget_set_size_request(scale, 200, -1);
        gtk_widget_set_valign(scale, GTK_ALIGN_CENTER);
        g_signal_connect(scale, "value-changed", G_CALLBACK(volume_changed), state);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), scale);
        adw_preferences_group_add(group, row);
    }
    adw_preferences_dialog_add(dialog, video);

    /* ---- input */
    group = new_group(input, "Keyboard",
        "Typing: what you type is what the C1P gets, for BASIC, the monitor and "
        "CONFIG. Positional: keys by their place on the matrix, held while "
        "down, for games.");
    adw_preferences_group_add(group,
        combo_row(state, "Key mode", NULL, "key_mode", OSI_KEYMODE_TYPING,
                  keymode_name, ROW_KEYMODE));
    adw_preferences_group_add(group,
        switch_row(state, "Enable gamepads", "Poll USB/Bluetooth gamepads "
                   "(applied when Preferences closes)", "enable_gamepad", 1, ROW_RESTART));

    group = new_group(input, "Gamepads",
        "Assigned to the two joysticks in connection order unless chosen here.");
    state->pad_group = GTK_WIDGET(group);
    rebuild_pad_rows(state);
    state->pad_generation = osisession_gamepad_generation(session);

    group = new_group(input, "Controls",
        "Keys and gamepad buttons are mapped in the Controllers window (F9): press Map, "
        "choose a control, then press the key or gamepad button to give it.");
    {
        GtkWidget *ctl = info_row("Controllers window", "The C1P's keyboard and both joysticks");
        GtkWidget *rst = info_row("Defaults", "Put every key and gamepad button back to its default");
        GtkWidget *open = gtk_button_new_with_label("Open");
        GtkWidget *reset = gtk_button_new_with_label("Defaults");
        gtk_widget_set_valign(open, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(reset, GTK_ALIGN_CENTER);
        g_signal_connect(open, "clicked", G_CALLBACK(on_open_controllers), state);
        g_signal_connect(reset, "clicked", G_CALLBACK(on_reset_controls), state);
        adw_action_row_add_suffix(ADW_ACTION_ROW(ctl), open);
        adw_action_row_add_suffix(ADW_ACTION_ROW(rst), reset);
        adw_preferences_group_add(group, ctl);
        adw_preferences_group_add(group, rst);
    }
    build_bindings_group(state, input);
    adw_preferences_dialog_add(dialog, input);

    /* ---- FujiNet */
    external_group = new_group(net, "FujiNet", NULL);
    adw_preferences_group_add(external_group,
        switch_row(state, "Enable FujiNet",
                   "Run the in-process FujiNet the card dials into. Off "
                   "means no network and a link-down card (applied when "
                   "Preferences closes).",
                   "enable_fujinet", 1, ROW_RESTART));
    external = switch_row(state, "Use external FujiNet",
                          "Skip the built-in FujiNet and dial another instance "
                          "at the address below (host:port, e.g. 192.168.1.20:11528; "
                          "empty is " EXTERNAL_PLACEHOLDER "). Set that instance's BoIP "
                          "listener to match (applied when Preferences closes).",
                          "fujinet_external", 0, ROW_RESTART);
    addr = adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(addr), "Address");
    gtk_widget_set_tooltip_text(addr, "host:port, or just a port; empty is " EXTERNAL_PLACEHOLDER);
    gtk_editable_set_text(GTK_EDITABLE(addr),
                          osisession_get_str(session, "fujinet_external_addr", ""));
    g_signal_connect(addr, "changed", G_CALLBACK(addr_changed), state);
    gtk_widget_set_sensitive(addr, adw_switch_row_get_active(ADW_SWITCH_ROW(external)));
    g_signal_connect(external, "notify::active", G_CALLBACK(external_toggled), addr);
    adw_preferences_group_add(external_group, external);
    adw_preferences_group_add(external_group, addr);
    {
        GtkWidget *web = info_row("Web UI",
                                  osisession_fujinet_external(session)
                                      ? "FujiNet is external"
                                      : osisession_fujinet_webui_url(session));
        GtkWidget *open = gtk_button_new_with_label("Open");
        GtkWidget *sd = info_row("SD folder", osisession_sd_path(session));
        gtk_widget_set_valign(open, GTK_ALIGN_CENTER);
        g_signal_connect(open, "clicked", G_CALLBACK(on_open_webui), state);
        adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(web), TRUE);
        adw_action_row_add_suffix(ADW_ACTION_ROW(web), open);
        adw_preferences_group_add(external_group, web);
        adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(sd), TRUE);
        adw_preferences_group_add(external_group, sd);
    }
    adw_preferences_dialog_add(dialog, net);

    g_signal_connect(dialog, "closed", G_CALLBACK(prefs_closed), state);
    state->pad_timer = g_timeout_add(1000, pad_tick, state);
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(parent));
}
