/*
 * window.c -- the main window: the display, a header-bar menu, a status bar,
 * keyboard capture, the cassette and Import Disk dialogs, paste and copy,
 * drops, gamepad hot-plug toasts and the FujiNet status.
 *
 * Keyboard events go to osisession_key_event with the UNSHIFTED key by
 * position (the hardware keycode through the session's evdev table) and the
 * character the key typed, so Typing mode types what you type and Positional
 * mode follows the keys' places, whatever the layout. App shortcuts are
 * Ctrl+Shift+letter or F-keys: plain Ctrl+letter is the C1P's CTRL key.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "window.h"

#include "controllers/controllers_window.h"
#include "debugger/dbg_window.h"
#include "display.h"
#include "fujilog.h"
#include "help/help_window.h"
#include "prefs.h"

#include <string.h>

struct _OsiWindow {
    AdwApplicationWindow parent_instance;

    osisession *session;
    GtkWidget *display;
    GtkWidget *toast_overlay;
    GtkWidget *status;          /* the FujiNet link text */
    GtkWidget *status_dot;
    GtkWidget *lock_pill;       /* SHIFT LOCK */
    GtkWidget *mode_label;      /* Typing / Positional */
    GtkWidget *tape_label;
    GtkWidget *paste_label;
    guint status_id;
    guint sysact_id;
    gboolean sysact_down[OSI_SYSACT_COUNT];
    guint8 key_down[512];       /* hardware keycodes held, for the repeat flag */
    unsigned pad_generation;
    gboolean fullscreen;
};

G_DEFINE_FINAL_TYPE(OsiWindow, osi_window, ADW_TYPE_APPLICATION_WINDOW)

void osi_window_toast(OsiWindow *self, const char *text)
{
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(self->toast_overlay),
                                adw_toast_new(text));
}

/* ---- the accent ------------------------------------------------------------ */

static GtkCssProvider *s_accent_css;

/* The accent moved toward white by t, for text on a dark theme: the
 * aluminium is too dim to read as a thin line there. */
static guint32 tint(guint32 rgb, double t)
{
    guint32 out = 0;
    int s;
    for (s = 16; s >= 0; s -= 8) {
        double c = (rgb >> s) & 0xFF;
        out |= (guint32)(c + (255 - c) * t + 0.5) << s;
    }
    return out;
}

static void load_accent_css(gboolean dark)
{
    char buf[1024];
    /* Dark text sits on the accent everywhere; as a text colour it is
     * only readable lightened on a dark theme, and the darker variant
     * stands in on a light one. */
    g_snprintf(buf, sizeof buf,
        ".osi-accent { background: #%06x; color: #1e1e1e; }\n"
        ".osi-accent:hover { background: shade(#%06x, 1.12); }\n"
        ".osi-accent-text { color: #%06x; font-weight: bold; }\n"
        ".osi-pill { padding: 1px 8px; border-radius: 9px; font-weight: bold; }\n"
        ".osi-dot { border-radius: 6px; min-width: 12px; min-height: 12px; }\n"
        ".osi-dot-on { background: #%06x; }\n"
        ".osi-dot-off { background: #808080; }\n",
        OSISESSION_ACCENT_RGB, OSISESSION_ACCENT_RGB,
        dark ? tint(OSISESSION_ACCENT_RGB, 0.4) : OSISESSION_ACCENT_DARK_RGB,
        OSISESSION_ACCENT_RGB);
    gtk_css_provider_load_from_string(s_accent_css, buf);
}

static void on_dark_changed(AdwStyleManager *sm, GParamSpec *ps, gpointer ud)
{
    (void)ps; (void)ud;
    load_accent_css(adw_style_manager_get_dark(sm));
}

void osi_install_accent_css(void)
{
    AdwStyleManager *sm = adw_style_manager_get_default();
    if (s_accent_css)
        return;
    s_accent_css = gtk_css_provider_new();
    load_accent_css(adw_style_manager_get_dark(sm));
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
        GTK_STYLE_PROVIDER(s_accent_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_signal_connect(sm, "notify::dark", G_CALLBACK(on_dark_changed), NULL);
}

/* ---- input ---------------------------------------------------------------- */

/* The key by position: the hardware key first (evdev through the session's
 * table); a keyval only for keys it has no entry for. */
static guint32 keysym_of(guint keyval, guint keycode)
{
    guint32 k = keycode >= 8 ? osisession_keysym_from_evdev(keycode - 8) : 0;
    return k ? k : gdk_keyval_to_lower(keyval);
}

/* The character the key typed, 0 for none (control characters are named by
 * their keysym, never by a character). */
static guint32 unicode_of(guint keyval)
{
    guint32 u = gdk_keyval_to_unicode(keyval);
    return (u < 0x20 || u == 0x7f) ? 0 : u;
}

static unsigned mods_of(GdkModifierType state)
{
    unsigned m = 0;
    if (state & GDK_SHIFT_MASK)   m |= OSI_MOD_SHIFT;
    if (state & GDK_CONTROL_MASK) m |= OSI_MOD_CTRL;
    if (state & GDK_ALT_MASK)     m |= OSI_MOD_ALT;
    if (state & GDK_META_MASK)    m |= OSI_MOD_META;
    return m;
}

static void restart_session(OsiWindow *self);

void osi_window_run_sysaction(OsiWindow *self, int sa)
{
    switch (sa) {
    case OSI_SYSACT_POWER_CYCLE:
        restart_session(self);
        break;
    case OSI_SYSACT_DEBUG_STOP:
        /* the debugger window attaches, which stops the machine */
        osi_debugger_show(GTK_WINDOW(self), self->session);
        break;
    default:
        break;
    }
}

/* An open dialog (Preferences, About, an alert) or menu has the keyboard:
 * Escape closes it and the arrows and Return move through it, instead of
 * driving the machine. The key capture sits on the window, ahead of them. */
static gboolean ui_has_keyboard(OsiWindow *self)
{
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(self));
    if (adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(self)))
        return TRUE;
    return focus && gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) != NULL;
}

gboolean osi_window_key(OsiWindow *self, guint keyval, guint keycode,
                       GdkModifierType state, gboolean down)
{
    guint32 keysym = keysym_of(keyval, keycode);
    unsigned mods = mods_of(state);
    int sa;

    if (!down) {
        if (keycode < sizeof self->key_down)
            self->key_down[keycode] = 0;
        if (keyval == GDK_KEY_F1 || keyval == GDK_KEY_F9 || keyval == GDK_KEY_F11 ||
            keyval == GDK_KEY_F12)
            return TRUE;
        if (ui_has_keyboard(self)) {
            /* still let go of a machine key held into the dialog */
            osisession_key_event(self->session, keysym, 0, 0, mods, 0);
            return FALSE;
        }
        sa = osisession_key_sysaction(self->session, keysym);
        if (sa >= 0) {
            self->sysact_down[sa] = FALSE;
            return TRUE;
        }
        return osisession_key_event(self->session, keysym, 0, 0, mods, 0) ? TRUE : FALSE;
    }

    if (ui_has_keyboard(self))
        return FALSE;

    /* The window's own keys, deliberately not bindable: they are how you
     * reach the panels that do the binding. */
    if (keyval == GDK_KEY_F1) {
        osi_help_for(GTK_WINDOW(self));
        return TRUE;
    }
    if (keyval == GDK_KEY_F9) {
        osi_controllers_toggle(GTK_WINDOW(self), self->session);
        return TRUE;
    }
    if (keyval == GDK_KEY_F12) {
        osi_debugger_toggle(GTK_WINDOW(self), self->session);
        return TRUE;
    }
    if (keyval == GDK_KEY_F11) {
        gtk_widget_activate_action(GTK_WIDGET(self), "win.fullscreen", NULL);
        return TRUE;
    }
    /* The menu accelerators are Ctrl+Shift+letter and Ctrl+comma; plain
     * Ctrl+letter is the C1P's CTRL key and goes to the machine. */
    if ((state & GDK_CONTROL_MASK) &&
        ((state & GDK_SHIFT_MASK) || keyval == GDK_KEY_comma))
        return FALSE;

    /* A system action is checked BEFORE the machine keys. Leading edge
     * only. */
    sa = osisession_key_sysaction(self->session, keysym);
    if (sa >= 0) {
        if (!self->sysact_down[sa]) {
            self->sysact_down[sa] = TRUE;
            osi_window_run_sysaction(self, sa);
        }
        return TRUE;
    }
    {
        /* GTK4 has no repeat flag: a keycode already down is a repeat */
        int repeat = 0;
        if (keycode < sizeof self->key_down) {
            repeat = self->key_down[keycode];
            self->key_down[keycode] = 1;
        }
        return osisession_key_event(self->session, keysym, unicode_of(keyval), 1,
                                    mods, repeat) ? TRUE : FALSE;
    }
}

static gboolean on_key_pressed(GtkEventControllerKey *ctrl, guint keyval,
                               guint keycode, GdkModifierType state,
                               gpointer user_data)
{
    (void)ctrl;
    return osi_window_key(user_data, keyval, keycode, state, TRUE);
}

static void on_key_released(GtkEventControllerKey *ctrl, guint keyval,
                            guint keycode, GdkModifierType state,
                            gpointer user_data)
{
    (void)ctrl;
    osi_window_key(user_data, keyval, keycode, state, FALSE);
}

void osi_window_release_keys(OsiWindow *self)
{
    osisession_release_all(self->session);
    memset(self->sysact_down, 0, sizeof self->sysact_down);
    memset(self->key_down, 0, sizeof self->key_down);
}

/* Losing focus with keys held would leave the machine believing they are
 * still down. */
static void on_focus_leave(GtkEventControllerFocus *ctrl, gpointer user_data)
{
    (void)ctrl;
    osi_window_release_keys(user_data);
}

/* ---- messages and file pickers ---------------------------------------------------- */

/* A dialog for anything the user has to read: a toast would vanish before
 * the reason was read, and the reason is the whole point. */
static void show_message(GtkWidget *over, const char *heading, const char *body)
{
    AdwDialog *dlg = adw_alert_dialog_new(heading, body);
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dlg), "ok", "OK");
    adw_dialog_present(dlg, over);
}

void osi_window_message(OsiWindow *self, const char *heading, const char *body)
{
    show_message(GTK_WIDGET(self), heading, body);
}

static GtkFileDialog *file_dialog(const char *title, const char *filter_name,
                                  const char *const *suffixes, const char *folder)
{
    GtkFileDialog *dlg = gtk_file_dialog_new();
    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    GtkFileFilter *images = gtk_file_filter_new();
    GtkFileFilter *all = gtk_file_filter_new();
    int i;

    /* suffixes match case-insensitively: DISK.65D is as good as disk.65d */
    gtk_file_filter_set_name(images, filter_name);
    for (i = 0; suffixes[i]; i++)
        gtk_file_filter_add_suffix(images, suffixes[i]);
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    g_list_store_append(filters, images);
    g_list_store_append(filters, all);
    gtk_file_dialog_set_title(dlg, title);
    gtk_file_dialog_set_filters(dlg, G_LIST_MODEL(filters));
    if (folder && *folder) {
        g_autoptr(GFile) dir = g_file_new_for_path(folder);
        gtk_file_dialog_set_initial_folder(dlg, dir);
    }
    g_object_unref(images);
    g_object_unref(all);
    g_object_unref(filters);
    return dlg;
}

static const char *const k_disk_exts[] = { "65d", "os5", "zip", NULL };
static const char *const k_tape_exts[] = { "bas", "lod", "txt", NULL };

/* ---- the display's shape ------------------------------------------------------------ */

/* The picture's shape from the "aspect" and "display_area" settings. */
static void apply_shape(OsiWindow *self)
{
    int num = 4, den = 3;
    osisession_display_aspect(osisession_get_int(self->session, "display_area", OSI_AREA_TV),
                              osisession_get_int(self->session, "aspect", 0) != 0,
                              &num, &den);
    osi_display_set_aspect(OSI_DISPLAY(self->display), num, den);
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

const char *osi_window_help_context(OsiWindow *self)
{
    static char ctx[64];
    AdwDialog *d = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(self));

    if (d && ADW_IS_PREFERENCES_DIALOG(d)) {
        const char *page = adw_preferences_dialog_get_visible_page_name(ADW_PREFERENCES_DIALOG(d));
        if (page) {
            g_snprintf(ctx, sizeof ctx, "prefs/%s", page);
            return ctx;
        }
    }
    return "main";
}

/* A toast with a Help button that opens the topic for what it announces. */
static void toast_with_help(OsiWindow *self, const char *text, const char *action)
{
    AdwToast *t = adw_toast_new(text);
    adw_toast_set_button_label(t, "Help");
    adw_toast_set_action_name(t, action);
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(self->toast_overlay), t);
}

/* The gamepad thread cannot call into GTK; it posts system actions and this
 * timer takes them. It also watches for gamepads coming and going, and says
 * so: a pad that drops off Bluetooth mid-game should not be a mystery. */
static gboolean update_status(gpointer user_data);

static gboolean sysact_drain_tick(gpointer user_data)
{
    OsiWindow *self = user_data;
    unsigned gen;
    int sa;
    while (osisession_sysaction_take(self->session, &sa))
        osi_window_run_sysaction(self, sa);

    gen = osisession_gamepad_generation(self->session);
    if (gen != self->pad_generation) {
        char text[160];
        self->pad_generation = gen;
        if (osisession_gamepad_last_event(self->session, text, sizeof text) > 0)
            osi_window_toast(self, text);
    }
    update_status(self);
    return G_SOURCE_CONTINUE;
}

/* ---- status --------------------------------------------------------------- */

static void sync_state(OsiWindow *self, const char *name, GVariant *state)
{
    GAction *a = g_action_map_lookup_action(G_ACTION_MAP(self), name);
    g_autoptr(GVariant) cur = a ? g_action_get_state(a) : NULL;
    if (a && cur && !g_variant_equal(cur, state))
        g_simple_action_set_state(G_SIMPLE_ACTION(a), state);
    else
        g_variant_unref(g_variant_ref_sink(state));
}

static gboolean update_status(gpointer user_data)
{
    OsiWindow *self = user_data;
    char text[300], st[160], tape[96] = "", paste[64] = "";
    gboolean on = FALSE, lock = FALSE;
    int mode = OSI_KEYMODE_TYPING;

    if (!osisession_is_running(self->session)) {
        g_snprintf(text, sizeof text, "Stopped");
    } else {
        int link = osisession_card_link_up(self->session);
        osi_tape_state ts;
        int pending;

        osisession_card_status(self->session, st, sizeof st);
        on = link == 1;
        g_snprintf(text, sizeof text, "FujiNet %s", st);
        if (osisession_is_paused(self->session)) {
            char paused[300];
            g_snprintf(paused, sizeof paused, "Paused \xe2\x80\x94 %s", text);
            g_strlcpy(text, paused, sizeof text);
        }
        lock = osisession_shift_lock(self->session) != 0;
        mode = osisession_key_mode(self->session);
        osisession_tape_state(self->session, &ts);
        if (ts.playing)
            g_snprintf(tape, sizeof tape, "Tape: playing %u%%",
                       ts.len ? (unsigned)((guint64)ts.pos * 100 / ts.len) : 0);
        else if (ts.recording)
            g_snprintf(tape, sizeof tape, "Tape: recording %u bytes", ts.recorded);
        else if (ts.recorded)
            g_snprintf(tape, sizeof tape, "Tape: %u bytes recorded", ts.recorded);
        pending = osisession_paste_pending(self->session);
        if (pending > 0)
            g_snprintf(paste, sizeof paste, "Pasting: %d left", pending);
    }
    gtk_label_set_text(GTK_LABEL(self->status), text);
    gtk_label_set_text(GTK_LABEL(self->tape_label), tape);
    gtk_widget_set_visible(self->tape_label, tape[0] != 0);
    gtk_label_set_text(GTK_LABEL(self->paste_label), paste);
    gtk_widget_set_visible(self->paste_label, paste[0] != 0);
    gtk_label_set_text(GTK_LABEL(self->mode_label),
                       mode == OSI_KEYMODE_POSITIONAL ? "Positional keys" : "Typing keys");
    if (lock) {
        gtk_widget_add_css_class(self->lock_pill, "osi-accent");
        gtk_widget_remove_css_class(self->lock_pill, "dim-label");
    } else {
        gtk_widget_remove_css_class(self->lock_pill, "osi-accent");
        gtk_widget_add_css_class(self->lock_pill, "dim-label");
    }
    if (on) {
        gtk_widget_add_css_class(self->status_dot, "osi-dot-on");
        gtk_widget_remove_css_class(self->status_dot, "osi-dot-off");
    } else {
        gtk_widget_add_css_class(self->status_dot, "osi-dot-off");
        gtk_widget_remove_css_class(self->status_dot, "osi-dot-on");
    }
    /* the menu's checks follow the session */
    sync_state(self, "pause", g_variant_new_boolean(osisession_is_paused(self->session) != 0));
    sync_state(self, "shift-lock", g_variant_new_boolean(lock));
    sync_state(self, "key-mode",
               g_variant_new_string(mode == OSI_KEYMODE_POSITIONAL ? "positional" : "typing"));
    return G_SOURCE_CONTINUE;
}

/* ---- media -------------------------------------------------------------------- */

/* A dropped or command-line file: a disk image goes to FujiNet's SD folder, a
 * tape file plays on the cassette, anything else lands in the SD folder. */
void osi_window_load_media(OsiWindow *self, const char *path)
{
    char dest[1024], msg[1300];

    if (osisession_import_media(self->session, path, dest, sizeof dest) != 0) {
        osi_window_toast(self, osisession_last_error(self->session));
        return;
    }
    if (osisession_media_is_tape(path)) {
        g_snprintf(msg, sizeof msg, "Playing %s on the cassette", base_name(path));
        toast_with_help(self, msg, "win.help-cassette");
    } else if (osisession_media_is_disk(path)) {
        g_snprintf(msg, sizeof msg, "Copied to %s \xe2\x80\x94 mount it from CONFIG", dest);
        toast_with_help(self, msg, "win.help-import");
    } else {
        g_snprintf(msg, sizeof msg, "Copied to %s", dest);
        osi_window_toast(self, msg);
    }
}

static void on_disks_chosen(GObject *src, GAsyncResult *res, gpointer user_data)
{
    OsiWindow *self = user_data;
    g_autoptr(GListModel) files = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(src), res, NULL);
    guint i, n = files ? g_list_model_get_n_items(files) : 0, ok = 0;
    char dest[1024] = "", msg[1300];

    for (i = 0; i < n; i++) {
        g_autoptr(GFile) f = g_list_model_get_item(files, i);
        g_autofree char *path = g_file_get_path(f);
        char d[1024];
        if (!path)
            continue;
        if (osisession_import_disk_to_sd(self->session, path, d, sizeof d) != 0) {
            osi_window_toast(self, osisession_last_error(self->session));
            continue;
        }
        g_strlcpy(dest, d, sizeof dest);
        ok++;
    }
    if (!ok)
        return;
    if (ok == 1)
        g_snprintf(msg, sizeof msg, "Copied to %s \xe2\x80\x94 mount it from CONFIG", dest);
    else
        g_snprintf(msg, sizeof msg, "%u disks copied to FujiNet's SD folder \xe2\x80\x94 "
                   "mount them from CONFIG", ok);
    toast_with_help(self, msg, "win.help-import");
}

static void action_import_sd(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    GtkFileDialog *dlg = file_dialog("Import Disk to SD",
        "OS-65D disks (*.65d, *.os5, *.zip)", k_disk_exts, NULL);
    (void)a; (void)p;
    gtk_file_dialog_open_multiple(dlg, GTK_WINDOW(self), NULL, on_disks_chosen, self);
    g_object_unref(dlg);
}

/* File > Open SD Folder: FujiNet's SD folder in the file manager. */
static void action_open_sd(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    const char *path = osisession_sd_path(self->session);
    g_autoptr(GFile) dir = path && *path ? g_file_new_for_path(path) : NULL;
    GtkFileLauncher *launcher;
    (void)a; (void)p;
    if (!dir) {
        osi_window_toast(self, "FujiNet's SD folder is not available");
        return;
    }
    g_mkdir_with_parents(path, 0755);
    launcher = gtk_file_launcher_new(dir);
    gtk_file_launcher_launch(launcher, GTK_WINDOW(self), NULL, NULL, NULL);
    g_object_unref(launcher);
}

static void on_tape_chosen(GObject *src, GAsyncResult *res, gpointer user_data)
{
    OsiWindow *self = user_data;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);
    g_autofree char *path = file ? g_file_get_path(file) : NULL;
    char msg[1300];
    if (!path)
        return;
    if (osisession_tape_play(self->session, path) != 0) {
        osi_window_toast(self, osisession_last_error(self->session));
        return;
    }
    g_snprintf(msg, sizeof msg, "Playing %s on the cassette", base_name(path));
    toast_with_help(self, msg, "win.help-cassette");
}

static void action_tape_play(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    GtkFileDialog *dlg = file_dialog("Play Tape",
        "BASIC listings and monitor loads (*.bas, *.lod, *.txt)", k_tape_exts, NULL);
    (void)a; (void)p;
    gtk_file_dialog_open(dlg, GTK_WINDOW(self), NULL, on_tape_chosen, self);
    g_object_unref(dlg);
}

static void action_tape_record(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    osisession_tape_record(self->session);
    toast_with_help(self, "Recording: type SAVE, then Cassette \xe2\x96\xb8 Stop",
                    "win.help-cassette");
}

static void action_tape_stop(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    osisession_tape_stop(self->session);
    osi_window_toast(self, "Cassette stopped");
}

static void on_tape_saved(GObject *src, GAsyncResult *res, gpointer user_data)
{
    OsiWindow *self = user_data;
    g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, NULL);
    g_autofree char *path = file ? g_file_get_path(file) : NULL;
    char msg[1300];
    if (!path)
        return;
    if (osisession_tape_save(self->session, path) != 0) {
        osi_window_toast(self, osisession_last_error(self->session));
        return;
    }
    g_snprintf(msg, sizeof msg, "Saved the recording to %s", base_name(path));
    osi_window_toast(self, msg);
}

static void action_tape_save(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    GtkFileDialog *dlg = file_dialog("Save Recording",
        "BASIC listings (*.bas, *.txt)", k_tape_exts, NULL);
    (void)a; (void)p;
    gtk_file_dialog_set_initial_name(dlg, "recording.bas");
    gtk_file_dialog_save(dlg, GTK_WINDOW(self), NULL, on_tape_saved, self);
    g_object_unref(dlg);
}

static gboolean on_drop(GtkDropTarget *t, const GValue *value, double x,
                        double y, gpointer user_data)
{
    OsiWindow *self = user_data;
    g_autofree char *path = NULL;
    (void)t; (void)x; (void)y;
    if (!G_VALUE_HOLDS(value, G_TYPE_FILE)) return FALSE;
    path = g_file_get_path(G_FILE(g_value_get_object(value)));
    if (!path) return FALSE;
    osi_window_load_media(self, path);
    return TRUE;
}

/* ---- Edit: copy and paste ------------------------------------------------------ */

static void action_copy_text(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    char text[8192];
    (void)a; (void)p;
    if (osisession_screen_text(self->session, text, sizeof text) <= 0) {
        osi_window_toast(self, "Nothing to copy");
        return;
    }
    gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(self)), text);
    osi_window_toast(self, "Screen text copied");
}

static void on_paste_text(GObject *src, GAsyncResult *res, gpointer user_data)
{
    OsiWindow *self = user_data;
    g_autofree char *text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(src), res, NULL);
    char msg[96];
    int n;
    if (!text || !*text) {
        osi_window_toast(self, "The clipboard has no text");
        return;
    }
    n = osisession_paste(self->session, text);
    g_snprintf(msg, sizeof msg, "Pasting %d characters", n);
    osi_window_toast(self, msg);
}

static void action_paste(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    gdk_clipboard_read_text_async(gtk_widget_get_clipboard(GTK_WIDGET(self)), NULL,
                                  on_paste_text, self);
}

static void action_cancel_paste(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    osisession_paste_cancel(self->session);
    osi_window_toast(self, "Paste cancelled");
}

/* ---- the machine and actions ------------------------------------------------- */

static void action_break(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    osisession_break(self->session);
}

static void action_power_cycle(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    (void)a; (void)p;
    restart_session(user_data);
}

static void action_pause(GSimpleAction *a, GVariant *value, gpointer user_data)
{
    OsiWindow *self = user_data;
    gboolean on = g_variant_get_boolean(value);
    g_simple_action_set_state(a, value);
    osisession_set_paused(self->session, on);
    update_status(self);
}

static void action_shift_lock(GSimpleAction *a, GVariant *value, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a;
    /* a latch: each press toggles it (the status poll sets the check) */
    if (g_variant_get_boolean(value) != (osisession_shift_lock(self->session) != 0)) {
        osisession_press(self->session, OSI_TARGET_SHIFT_LOCK, 1);
        osisession_press(self->session, OSI_TARGET_SHIFT_LOCK, 0);
    }
    update_status(self);
}

static void action_key_mode(GSimpleAction *a, GVariant *value, gpointer user_data)
{
    OsiWindow *self = user_data;
    const char *m = g_variant_get_string(value, NULL);
    g_simple_action_set_state(a, value);
    osisession_set_key_mode(self->session,
                            strcmp(m, "positional") == 0 ? OSI_KEYMODE_POSITIONAL
                                                         : OSI_KEYMODE_TYPING);
    osisession_set_int(self->session, "key_mode",
                       strcmp(m, "positional") == 0 ? OSI_KEYMODE_POSITIONAL
                                                    : OSI_KEYMODE_TYPING);
    update_status(self);
}

static void action_controllers(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    osi_controllers_toggle(GTK_WINDOW(self), self->session);
}

static void action_debugger(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    osi_debugger_toggle(GTK_WINDOW(self), self->session);
}

static void action_fullscreen(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    self->fullscreen = !self->fullscreen;
    if (self->fullscreen) gtk_window_fullscreen(GTK_WINDOW(self));
    else gtk_window_unfullscreen(GTK_WINDOW(self));
}

static void action_fujinet_config(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    if (osisession_fujinet_external(self->session)) {
        osi_window_toast(self, "FujiNet is external: use its own web UI");
        return;
    }
    if (!osisession_fujinet_running(self->session)) {
        osi_window_toast(self, "FujiNet is not running");
        return;
    }
    osi_fujiconfig_show(GTK_WINDOW(self), self->session);
}

static void action_fujinet_log(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    if (osisession_fujinet_external(self->session)) {
        osi_window_toast(self, "FujiNet is external: see its own console");
        return;
    }
    osi_fujilog_show(GTK_WINDOW(self), self->session);
}

/* Power-cycle onto the settings store's options (a full restart if FujiNet,
 * audio or the gamepads were switched). Preferences hands this to
 * osi_prefs_show() as its close callback. */
static void restart_session(OsiWindow *self)
{
    if (osisession_restart(self->session) != 0) {
        show_message(GTK_WIDGET(self), "The C1P Did Not Start",
                     osisession_last_error(self->session));
        return;
    }
    /* the picture may be another size now */
    apply_shape(self);
    osi_window_toast(self, "Power cycled");
}

static void action_fujinet_restart(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    if (osisession_restart(self->session) != 0) {
        show_message(GTK_WIDGET(self), "FujiNet Did Not Restart",
                     osisession_last_error(self->session));
        return;
    }
    apply_shape(self);
    osi_window_toast(self, "FujiNet restarted (the C1P was power cycled with it)");
}

static void action_prefs(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    (void)a; (void)p;
    osi_prefs_show(self, self->session, restart_session);
}

static void action_quit(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    (void)a; (void)p;
    gtk_window_close(GTK_WINDOW(user_data));
}

static void action_help_import(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    (void)a; (void)p;
    osi_help_show(GTK_WINDOW(user_data), "import-sd");
}

static void action_help_cassette(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    (void)a; (void)p;
    osi_help_show(GTK_WINDOW(user_data), "cassette");
}

static void action_help_main(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    (void)a; (void)p;
    osi_help_show(GTK_WINDOW(user_data), "main");
}

static void action_about(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    OsiWindow *self = user_data;
    AdwDialog *about;
    (void)a; (void)p;
    about = adw_about_dialog_new();
    adw_about_dialog_set_application_name(ADW_ABOUT_DIALOG(about), "FujiNet Go OSI");
    adw_about_dialog_set_application_icon(ADW_ABOUT_DIALOG(about), osi_icon_name());
    adw_about_dialog_set_version(ADW_ABOUT_DIALOG(about), OSI_VERSION_STRING);
    adw_about_dialog_set_developer_name(ADW_ABOUT_DIALOG(about), "Thomas Cherryhomes");
    adw_about_dialog_set_copyright(ADW_ABOUT_DIALOG(about), "\xc2\xa9 2026 Thomas Cherryhomes");
    adw_about_dialog_set_website(ADW_ABOUT_DIALOG(about), "https://fujinet.online/");
    adw_about_dialog_set_issue_url(ADW_ABOUT_DIALOG(about),
        "https://github.com/FujiNetWIFI/fujinet-go-osi-desktop/issues");
    adw_about_dialog_set_license_type(ADW_ABOUT_DIALOG(about), GTK_LICENSE_GPL_3_0);
    adw_about_dialog_set_comments(ADW_ABOUT_DIALOG(about),
        "An Ohio Scientific Challenger 1P with the FujiNet card on J1. The "
        "machine is the Model 600 board's NMOS 6502, its screen, keyboard and "
        "cassette, the optional Model 630 colour expander and the card's RAM, "
        "floppy controller and FujiNet pipe. The FujiNet firmware and the card "
        "are by Thomas Cherryhomes and the FujiNet contributors "
        "(GPL-3.0-or-later). The C1P's ROMs are built in.");
    adw_dialog_present(about, GTK_WIDGET(self));
}

void osi_window_apply_aspect(OsiWindow *self, int aspect)
{
    (void)aspect;
    apply_shape(self);
}

void osi_window_apply_smooth(OsiWindow *self, gboolean smooth)
{
    osi_display_set_smooth(OSI_DISPLAY(self->display), smooth);
}

/* app.help: every window's Ctrl+Shift+H, for what it shows. Not a cast of
 * the active window: it can be the debugger, the controllers or the log. */
static void action_help(GSimpleAction *a, GVariant *p, gpointer user_data)
{
    (void)a; (void)p;
    osi_help_for(gtk_application_get_active_window(GTK_APPLICATION(user_data)));
}

static const GActionEntry app_actions[] = {
    { "help", action_help, NULL, NULL, NULL, { 0 } },
};

static const GActionEntry win_actions[] = {
    { "import-sd", action_import_sd, NULL, NULL, NULL, { 0 } },
    { "open-sd", action_open_sd, NULL, NULL, NULL, { 0 } },
    { "tape-play", action_tape_play, NULL, NULL, NULL, { 0 } },
    { "tape-record", action_tape_record, NULL, NULL, NULL, { 0 } },
    { "tape-stop", action_tape_stop, NULL, NULL, NULL, { 0 } },
    { "tape-save", action_tape_save, NULL, NULL, NULL, { 0 } },
    { "copy-text", action_copy_text, NULL, NULL, NULL, { 0 } },
    { "paste", action_paste, NULL, NULL, NULL, { 0 } },
    { "cancel-paste", action_cancel_paste, NULL, NULL, NULL, { 0 } },
    { "break", action_break, NULL, NULL, NULL, { 0 } },
    { "power-cycle", action_power_cycle, NULL, NULL, NULL, { 0 } },
    { "pause", NULL, NULL, "false", action_pause, { 0 } },
    { "shift-lock", NULL, NULL, "false", action_shift_lock, { 0 } },
    { "key-mode", NULL, "s", "'typing'", action_key_mode, { 0 } },
    { "controllers", action_controllers, NULL, NULL, NULL, { 0 } },
    { "debugger", action_debugger, NULL, NULL, NULL, { 0 } },
    { "fullscreen", action_fullscreen, NULL, NULL, NULL, { 0 } },
    { "fujinet-config", action_fujinet_config, NULL, NULL, NULL, { 0 } },
    { "fujinet-log", action_fujinet_log, NULL, NULL, NULL, { 0 } },
    { "fujinet-restart", action_fujinet_restart, NULL, NULL, NULL, { 0 } },
    { "prefs", action_prefs, NULL, NULL, NULL, { 0 } },
    { "help-main", action_help_main, NULL, NULL, NULL, { 0 } },
    { "help-import", action_help_import, NULL, NULL, NULL, { 0 } },
    { "help-cassette", action_help_cassette, NULL, NULL, NULL, { 0 } },
    { "about", action_about, NULL, NULL, NULL, { 0 } },
    { "quit", action_quit, NULL, NULL, NULL, { 0 } },
};

/* ---- construction --------------------------------------------------------- */

static GMenuItem *mode_item(const char *label, const char *value)
{
    GMenuItem *it = g_menu_item_new(label, NULL);
    g_menu_item_set_action_and_target(it, "win.key-mode", "s", value);
    return it;
}

static GMenu *build_menu(void)
{
    GMenu *menu = g_menu_new();
    GMenu *file = g_menu_new(), *tape = g_menu_new(), *edit = g_menu_new();
    GMenu *mach = g_menu_new(), *keys = g_menu_new(), *view = g_menu_new();
    GMenu *fuji = g_menu_new(), *help = g_menu_new(), *quit = g_menu_new();
    GMenuItem *it;

    g_menu_append(file, "_Import Disk to SD\xe2\x80\xa6", "win.import-sd");
    g_menu_append(file, "Open SD Fol_der", "win.open-sd");
    g_menu_append(tape, "_Play Tape\xe2\x80\xa6", "win.tape-play");
    g_menu_append(tape, "_Record", "win.tape-record");
    g_menu_append(tape, "S_top", "win.tape-stop");
    g_menu_append(tape, "_Save Recording\xe2\x80\xa6", "win.tape-save");
    g_menu_append_submenu(file, "_Cassette", G_MENU_MODEL(tape));
    g_menu_append(quit, "_Quit", "win.quit");
    g_menu_append_section(file, NULL, G_MENU_MODEL(quit));

    g_menu_append(edit, "Copy Screen _Text", "win.copy-text");
    g_menu_append(edit, "_Paste", "win.paste");
    g_menu_append(edit, "_Cancel Paste", "win.cancel-paste");

    g_menu_append(mach, "_Break (Pause)", "win.break");
    g_menu_append(mach, "Power C_ycle", "win.power-cycle");
    g_menu_append(mach, "_Pause", "win.pause");
    g_menu_append(mach, "_SHIFT LOCK", "win.shift-lock");
    it = mode_item("_Typing keys", "typing");
    g_menu_append_item(keys, it);
    g_object_unref(it);
    it = mode_item("P_ositional keys", "positional");
    g_menu_append_item(keys, it);
    g_object_unref(it);
    g_menu_append_section(mach, NULL, G_MENU_MODEL(keys));
    g_menu_append(mach, "Pr_eferences\xe2\x80\xa6", "win.prefs");

    g_menu_append(view, "_Controllers (F9)", "win.controllers");
    g_menu_append(view, "_Debugger (F12)", "win.debugger");
    g_menu_append(view, "_Full Screen (F11)", "win.fullscreen");

    g_menu_append(fuji, "Open _Web UI", "win.fujinet-config");
    g_menu_append(fuji, "Console _Log", "win.fujinet-log");
    g_menu_append(fuji, "_Restart FujiNet", "win.fujinet-restart");

    g_menu_append(help, "_Help (F1)", "app.help");
    g_menu_append(help, "_About FujiNet Go OSI", "win.about");

    g_menu_append_submenu(menu, "_File", G_MENU_MODEL(file));
    g_menu_append_submenu(menu, "_Edit", G_MENU_MODEL(edit));
    g_menu_append_submenu(menu, "_Machine", G_MENU_MODEL(mach));
    g_menu_append_submenu(menu, "_View", G_MENU_MODEL(view));
    g_menu_append_submenu(menu, "Fuji_Net", G_MENU_MODEL(fuji));
    g_menu_append_submenu(menu, "_Help", G_MENU_MODEL(help));

    g_object_unref(file); g_object_unref(tape); g_object_unref(edit);
    g_object_unref(mach); g_object_unref(keys); g_object_unref(view);
    g_object_unref(fuji); g_object_unref(help); g_object_unref(quit);
    return menu;
}

static void osi_window_dispose(GObject *object)
{
    OsiWindow *self = OSI_WINDOW(object);
    if (self->status_id) {
        g_source_remove(self->status_id);
        self->status_id = 0;
    }
    if (self->sysact_id) {
        g_source_remove(self->sysact_id);
        self->sysact_id = 0;
    }
    G_OBJECT_CLASS(osi_window_parent_class)->dispose(object);
}

static void osi_window_class_init(OsiWindowClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = osi_window_dispose;
}

static void osi_window_init(OsiWindow *self)
{
    (void)self;
}

GtkWidget *osi_window_new(AdwApplication *app, osisession *session)
{
    OsiWindow *self = g_object_new(OSI_TYPE_WINDOW, "application", app, NULL);
    GtkWidget *header, *menu_button, *toolbar, *status_box, *spacer;
    GtkEventController *keys, *focus;
    g_autoptr(GMenu) menu = NULL;
    int num = 4, den = 3;

    self->session = session;
    osi_install_accent_css();

    gtk_window_set_title(GTK_WINDOW(self), "FujiNet Go OSI");
    gtk_window_set_icon_name(GTK_WINDOW(self), osi_icon_name());
    osisession_display_aspect(osisession_get_int(session, "display_area", OSI_AREA_TV),
                              osisession_get_int(session, "aspect", 0) != 0, &num, &den);
    /* the picture 960 wide under the header and the status bar */
    gtk_window_set_default_size(GTK_WINDOW(self), 960, 960 * den / num + 46 + 40);

    g_action_map_add_action_entries(G_ACTION_MAP(self), win_actions,
                                    G_N_ELEMENTS(win_actions), self);
    if (!g_action_map_lookup_action(G_ACTION_MAP(app), "help"))
        g_action_map_add_action_entries(G_ACTION_MAP(app), app_actions,
                                        G_N_ELEMENTS(app_actions), app);
    {
        static const char *const prefs_accels[] = { "<Control>comma", NULL };
        static const char *const import_accels[] = { "<Control><Shift>i", NULL };
        static const char *const copy_accels[] = { "<Control><Shift>c", NULL };
        static const char *const paste_accels[] = { "<Control><Shift>v", NULL };
        static const char *const cycle_accels[] = { "<Control><Shift>r", NULL };
        static const char *const quit_accels[] = { "<Control><Shift>q", NULL };
        static const char *const help_accels[] = { "<Control><Shift>h", NULL };
        gtk_application_set_accels_for_action(GTK_APPLICATION(app), "app.help", help_accels);
        gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.prefs", prefs_accels);
        gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.import-sd", import_accels);
        gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.copy-text", copy_accels);
        gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.paste", paste_accels);
        gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.power-cycle", cycle_accels);
        gtk_application_set_accels_for_action(GTK_APPLICATION(app), "win.quit", quit_accels);
    }

    header = adw_header_bar_new();
    menu = build_menu();
    menu_button = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu_button), "open-menu-symbolic");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_button), G_MENU_MODEL(menu));
    gtk_menu_button_set_primary(GTK_MENU_BUTTON(menu_button), TRUE);
    gtk_widget_set_tooltip_text(menu_button, "Main Menu");
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), menu_button);

    /* the status area, along the bottom */
    status_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(status_box, 12);
    gtk_widget_set_margin_end(status_box, 12);
    gtk_widget_set_margin_top(status_box, 6);
    gtk_widget_set_margin_bottom(status_box, 6);
    self->status_dot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(self->status_dot, "osi-dot");
    gtk_widget_add_css_class(self->status_dot, "osi-dot-off");
    gtk_widget_set_valign(self->status_dot, GTK_ALIGN_CENTER);
    self->status = gtk_label_new("Starting...");
    gtk_widget_add_css_class(self->status, "dim-label");
    gtk_label_set_ellipsize(GTK_LABEL(self->status), PANGO_ELLIPSIZE_MIDDLE);
    spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(spacer, TRUE);
    self->paste_label = gtk_label_new("");
    self->tape_label = gtk_label_new("");
    self->mode_label = gtk_label_new("Typing keys");
    gtk_widget_add_css_class(self->mode_label, "dim-label");
    self->lock_pill = gtk_label_new("SHIFT LOCK");
    gtk_widget_add_css_class(self->lock_pill, "osi-pill");
    gtk_widget_add_css_class(self->lock_pill, "dim-label");
    gtk_widget_set_visible(self->tape_label, FALSE);
    gtk_widget_set_visible(self->paste_label, FALSE);
    gtk_box_append(GTK_BOX(status_box), self->status_dot);
    gtk_box_append(GTK_BOX(status_box), self->status);
    gtk_box_append(GTK_BOX(status_box), spacer);
    gtk_box_append(GTK_BOX(status_box), self->paste_label);
    gtk_box_append(GTK_BOX(status_box), self->tape_label);
    gtk_box_append(GTK_BOX(status_box), self->mode_label);
    gtk_box_append(GTK_BOX(status_box), self->lock_pill);

    self->display = osi_display_new(session);
    apply_shape(self);
    osi_display_set_smooth(OSI_DISPLAY(self->display),
        osisession_get_int(session, "smooth", 0) != 0);

    {
        GtkDropTarget *drop = gtk_drop_target_new(G_TYPE_FILE, GDK_ACTION_COPY);
        g_signal_connect(drop, "drop", G_CALLBACK(on_drop), self);
        gtk_widget_add_controller(self->display, GTK_EVENT_CONTROLLER(drop));
    }

    self->toast_overlay = adw_toast_overlay_new();
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(self->toast_overlay), self->display);

    toolbar = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar), header);
    adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(toolbar), status_box);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar), self->toast_overlay);
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(self), toolbar);

    /* Capture on the WINDOW so input works no matter what has focus. */
    keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), self);
    g_signal_connect(keys, "key-released", G_CALLBACK(on_key_released), self);
    gtk_widget_add_controller(GTK_WIDGET(self), keys);

    focus = gtk_event_controller_focus_new();
    g_signal_connect(focus, "leave", G_CALLBACK(on_focus_leave), self);
    gtk_widget_add_controller(GTK_WIDGET(self), focus);

    self->status_id = 0;
    /* The current pad set is the baseline: no toast for pads that were
     * already plugged in at launch. */
    self->pad_generation = osisession_gamepad_generation(session);
    self->sysact_id = g_timeout_add(250, sysact_drain_tick, self);
    update_status(self);

    /* OSI_OPEN_CONTROLLERS=1 / OSI_OPEN_DEBUGGER=1 / OSI_OPEN_SETTINGS=1
     * open those windows at launch, following the family's convention: the
     * way in when the app misbehaves before the menu is reachable. */
    {
        const char *env = g_getenv("OSI_OPEN_CONTROLLERS");
        if (env && *env && *env != '0')
            osi_controllers_toggle(GTK_WINDOW(self), session);
        env = g_getenv("OSI_OPEN_DEBUGGER");
        if (env && *env && *env != '0')
            osi_debugger_show(GTK_WINDOW(self), session);
        env = g_getenv("OSI_OPEN_SETTINGS");
        if (env && *env && *env != '0')
            osi_prefs_show(self, session, restart_session);
    }
    return GTK_WIDGET(self);
}
