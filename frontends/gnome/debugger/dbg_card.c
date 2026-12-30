/*
 * The debugger's Card & I/O tab and its Sound tab.
 *
 *   Card & I/O  the FujiNet card on J1 (its RAM blocks, NVRAM and DIP
 *               switches, CONFIG's preferences, the floppy PIA and ACIA, both
 *               drives, the track, the index hole and slot under the head,
 *               the pipe), the keyboard as the 8 x 8 matrix with the row
 *               select, SHIFT LOCK and BREAK, $D800, the cassette ACIA, and
 *               every access to the I/O registers with the PC that made it.
 *   Sound       the DAC, the 630's tone generator and the sound-register
 *               accesses ($DF00, $D800, $F7C0, $F7E0) as a timeline.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "dbg_common.h"

#include <string.h>

#define IO_MAX 400
#define CELL_W 90
#define CELL_H 22
#define LABEL_W 56

struct DbgCard {
    osisession *session;
    osidebug *dbg;
    osidebug_io io;
    osidebug_card card;
    osidebug_video vid;

    GtkWidget *matrix;
    GtkLabel *card_text, *io_text, *sound_text;
    GtkWidget *meter;
    GtkTextView *io_log, *snd_log;
    int last_io_count, last_snd_count;
    uint64_t last_io_sig, last_snd_sig;
};

/* What an I/O address is, for the logs. */
static const char *io_name(unsigned a)
{
    if (a >= 0xC000 && a <= 0xC00F) return a & 1 ? "floppy PIA (B side)" : "floppy PIA (A side)";
    if (a >= 0xC010 && a <= 0xC01F) return a & 1 ? "floppy ACIA data" : "floppy ACIA status";
    if (a == 0xC200) return "pipe GETC/PUTC";
    if (a == 0xC201) return "pipe STATUS";
    if (a == 0xC202) return "pipe TICK";
    if (a >= 0xC200 && a <= 0xC2FF) return "pipe";
    if (a == 0xD800) return "control $D800";
    if (a == 0xDF00) return "keyboard / DAC";
    if (a == 0xF000) return "cassette ACIA status";
    if (a == 0xF001) return "cassette ACIA data";
    if (a == 0xF7C0) return "630 tone divisor";
    if (a == 0xF7E0) return "630 control";
    return "";
}

/* ---- the keyboard matrix ---------------------------------------------------------- */

static void draw_matrix(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer ud)
{
    DbgCard *c = ud;
    GtkWidget *wg = GTK_WIDGET(area);
    int row, col;
    (void)width; (void)height;

    for (row = 0; row < OSI_KEY_ROWS; row++) {
        const gboolean selected = !((c->io.row_select >> row) & 1);
        char t[8];
        const double y = row * (CELL_H + 3);
        g_snprintf(t, sizeof t, "row %d", row);
        dbg_set_fg(cr, wg, selected ? 1.0 : 0.6);
        dbg_draw_text(cr, wg, t, 0, y + 3, TRUE, 12);
        for (col = 0; col < OSI_KEY_COLS; col++) {
            const char *name = osi_key_name(row, col);
            const gboolean down = (c->io.matrix[row] >> col) & 1;
            const double x = LABEL_W + col * (CELL_W + 3);
            cairo_rectangle(cr, x + 0.5, y + 0.5, CELL_W - 1, CELL_H - 1);
            if (down) {
                dbg_set_rgb(cr, OSISESSION_ACCENT_RGB, 1.0);
                cairo_fill_preserve(cr);
            }
            dbg_set_fg(cr, wg, selected ? 0.8 : 0.25);
            cairo_set_line_width(cr, selected ? 1.5 : 1);
            cairo_stroke(cr);
            if (name) {
                if (down) dbg_set_rgb(cr, 0x1E1A14, 1.0);
                else dbg_set_fg(cr, wg, 0.85);
                dbg_draw_centred(cr, wg, name, x, y, CELL_W, CELL_H, FALSE);
            }
        }
    }
}

/* ---- the logs ------------------------------------------------------------------------ */

static void log_line(GString *s, const osidebug_io_event *e)
{
    g_string_append_printf(s, "frame %-6u  pc $%04X  %-5s $%04X = $%02X  %s\n", e->frame, e->pc,
                           e->is_write ? "write" : "read", e->addr, e->value, io_name(e->addr));
}

static void refresh_log(DbgCard *c, GtkTextView *view, gboolean sound, int *last_count,
                        uint64_t *last_sig)
{
    static osidebug_io_event ev[IO_MAX];
    GString *s;
    uint64_t sig;
    const int n = osidebug_io_events(c->dbg, ev, IO_MAX);
    int i, shown = 0;

    sig = n ? ev[n - 1].cycle ^ ((uint64_t)n << 48) : 0;
    if (n == *last_count && sig == *last_sig)
        return;
    *last_count = n;
    *last_sig = sig;
    s = g_string_new(NULL);
    for (i = 0; i < n; i++) {
        const unsigned a = ev[i].addr;
        if (sound && a != 0xDF00 && a != 0xD800 && a != 0xF7C0 && a != 0xF7E0)
            continue;
        log_line(s, &ev[i]);
        shown++;
    }
    if (!shown)
        g_string_append(s, sound ? "(no sound-register accesses since the debugger attached)\n"
                                 : "(no I/O accesses since the debugger attached)\n");
    dbg_log_note_reader(view);
    dbg_set_text_follow(view, s->str, dbg_log_following(view));
    g_string_free(s, TRUE);
}

static void on_io_clear(GtkButton *b, gpointer ud)
{
    DbgCard *c = ud;
    (void)b;
    osidebug_io_events_clear(c->dbg);
    c->last_io_count = c->last_snd_count = -1;
    refresh_log(c, c->io_log, FALSE, &c->last_io_count, &c->last_io_sig);
}

/* ---- refresh ------------------------------------------------------------------------- */

void dbg_card_refresh(DbgCard *c, gboolean live)
{
    static char text[3000];
    const osidebug_card *d;
    const osidebug_io *i;
    int len = 0;
    (void)live;

    osidebug_io_get(c->dbg, &c->io);
    osidebug_card_get(c->dbg, &c->card);
    osidebug_video_get(c->dbg, &c->vid);
    d = &c->card;
    i = &c->io;
    gtk_widget_queue_draw(c->matrix);

    if (!d->present) {
        gtk_label_set_text(c->card_text, "No FujiNet card on J1 (Preferences: FujiNet card on J1).");
    } else {
        len += g_snprintf(text + len, sizeof text - len,
            "Link        %s   state %s\n"
            "RAM         enabled $%02X (bits 0-2 the 8K blocks, 3 the floppy)   saved $%02X   "
            "DIPs forced off $%02X\n"
            "CONFIG      prefs $%02X (bit 0 48 x 12, 1 colour, 2 32 x 28)\n\n"
            "Floppy PIA $C000   ORA $%02X DDRA $%02X CRA $%02X   ORB $%02X DDRB $%02X CRB $%02X   "
            "port A reads $%02X\n"
            "Floppy ACIA $C010  CR $%02X SR $%02X RDR $%02X\n"
            "Drive       %c selected   tracks A %d  B %d   head %s   write gate %s\n"
            "Disks       A %s%s   B %s%s   C %s%s   D %s%s\n"
            "Under head  index %s   %u us into the turn   slot %d%s   track buffer %s\n\n"
            "Pipe $C200  status $%02X   %d byte%s waiting   %d queued out   tick $%02X\n",
            d->link_up ? "up" : "down",
            d->link_state == 0 ? "idle" : d->link_state == 1 ? "waiting for a reply" : "orphaned",
            d->enabled, d->saved, d->forced_off, d->prefs,
            d->pia_ora, d->pia_ddra, d->pia_cra, d->pia_orb, d->pia_ddrb, d->pia_crb, d->pia_in_a,
            d->acia_cr, d->acia_sr, d->acia_rdr,
            'A' + d->drive, d->track[0], d->track[1], d->track[2], d->track[3], d->head_loaded ? "loaded" : "up",
            d->writing ? "open" : "closed",
            (d->present_mask & 1) ? "mounted" : "empty", (d->wprot_mask & 1) ? " (protected)" : "",
            (d->present_mask & 2) ? "mounted" : "empty", (d->wprot_mask & 2) ? " (protected)" : "",
            (d->present_mask & 4) ? "mounted" : "empty", (d->wprot_mask & 4) ? " (protected)" : "",
            (d->present_mask & 8) ? "mounted" : "empty", (d->wprot_mask & 8) ? " (protected)" : "",
            d->index ? "yes" : "no", d->rev_pos_us, d->slot, d->slot < 0 ? " (in the hole)" : "",
            d->track_loaded ? "loaded" : "empty",
            d->pipe_status, d->pipe_avail, d->pipe_avail == 1 ? "" : "s", d->pipe_tx, d->tick);
        gtk_label_set_text(c->card_text, text);
    }

    len = 0;
    len += g_snprintf(text + len, sizeof text - len,
        "Keyboard $DF00   row select $%02X   reads as $%02X   SHIFT LOCK %s   BREAK %s\n"
        "Control  $D800   $%02X   %s, colour %s, DAC %s   (630 %s)\n"
        "Cassette $F000   CR $%02X SR $%02X RDR $%02X TDR $%02X   %d baud   tape %s",
        i->row_select, i->reads_as, i->shift_lock ? "on" : "off", i->break_held ? "held" : "up",
        c->vid.d800, c->vid.wide ? "64 x 16" : "32 x 32", c->vid.color_on ? "on" : "off",
        c->vid.dac_on ? "on" : "off", c->vid.has630 ? "fitted" : "absent",
        i->acia_cr, i->acia_sr, i->acia_rdr, i->acia_tdr, i->baud,
        i->tape_playing ? "playing" : i->tape_recording ? "recording" : "stopped");
    if (i->tape_playing)
        len += g_snprintf(text + len, sizeof text - len, " (%u of %u bytes)", i->tape_pos, i->tape_len);
    if (i->tape_recorded)
        g_snprintf(text + len, sizeof text - len, "   %u bytes recorded", i->tape_recorded);
    gtk_label_set_text(c->io_text, text);

    refresh_log(c, c->io_log, FALSE, &c->last_io_count, &c->last_io_sig);
}

void dbg_sound_refresh(DbgCard *c, gboolean live)
{
    char text[900];
    const osidebug_io *i;
    (void)live;

    osidebug_io_get(c->dbg, &c->io);
    i = &c->io;
    g_snprintf(text, sizeof text,
        "DAC           %s   input $%02X (the last write to $DF00)\n"
        "630 tone      %s   divisor $%02X   %d Hz   control $F7E0 = $%02X\n"
        "Audio         %llu samples made",
        i->dac_on ? "on" : "off", i->dac_value, i->tone_on ? "on" : "off", i->tone_div,
        i->tone_hz, i->ctl630, (unsigned long long)i->audio_samples);
    gtk_label_set_text(c->sound_text, text);
    gtk_level_bar_set_value(GTK_LEVEL_BAR(c->meter), i->dac_on ? i->dac_value : 0);
    refresh_log(c, c->snd_log, TRUE, &c->last_snd_count, &c->last_snd_sig);
}

/* ---- construction -------------------------------------------------------------------- */

static GtkWidget *mono_text(GtkLabel **out)
{
    GtkWidget *l = gtk_label_new("");
    gtk_widget_add_css_class(l, "monospace");
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_yalign(GTK_LABEL(l), 0);
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_width_chars(GTK_LABEL(l), 60);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 110);
    *out = GTK_LABEL(l);
    return l;
}

DbgCard *dbg_card_new(osisession *session, osidebug *dbg, GtkWidget **card_root,
                      GtkWidget **sound_root)
{
    DbgCard *c = g_new0(DbgCard, 1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *sbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *logrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *clear = gtk_button_new_with_label("Clear");
    GtkWidget *io_scroll, *snd_scroll, *page;

    c->session = session;
    c->dbg = dbg;
    c->last_io_count = c->last_snd_count = -1;

    c->matrix = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(c->matrix),
                                       LABEL_W + OSI_KEY_COLS * (CELL_W + 3));
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(c->matrix), OSI_KEY_ROWS * (CELL_H + 3));
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(c->matrix), draw_matrix, c, NULL);
    gtk_widget_set_halign(c->matrix, GTK_ALIGN_START);

    io_scroll = dbg_mono_view(&c->io_log, FALSE);
    gtk_text_view_set_wrap_mode(c->io_log, GTK_WRAP_WORD_CHAR);
    dbg_log_make(c->io_log);
    gtk_widget_set_size_request(io_scroll, -1, 150);
    gtk_widget_set_vexpand(io_scroll, FALSE);
    g_signal_connect(clear, "clicked", G_CALLBACK(on_io_clear), c);
    gtk_box_append(GTK_BOX(logrow), dbg_heading("I/O accesses"));
    gtk_box_append(GTK_BOX(logrow), clear);

    gtk_box_append(GTK_BOX(box), dbg_heading("FujiNet card"));
    gtk_box_append(GTK_BOX(box), mono_text(&c->card_text));
    gtk_box_append(GTK_BOX(box), dbg_heading("Keyboard matrix (a lit key is down; the selected rows are outlined)"));
    gtk_box_append(GTK_BOX(box), c->matrix);
    gtk_box_append(GTK_BOX(box), mono_text(&c->io_text));
    gtk_box_append(GTK_BOX(box), logrow);
    gtk_box_append(GTK_BOX(box), io_scroll);

    c->meter = gtk_level_bar_new_for_interval(0, 255);
    gtk_level_bar_set_mode(GTK_LEVEL_BAR(c->meter), GTK_LEVEL_BAR_MODE_CONTINUOUS);
    gtk_widget_add_css_class(c->meter, "osi-meter");
    gtk_widget_set_size_request(c->meter, 360, 10);
    gtk_widget_set_halign(c->meter, GTK_ALIGN_START);
    snd_scroll = dbg_mono_view(&c->snd_log, FALSE);
    dbg_log_make(c->snd_log);
    gtk_box_append(GTK_BOX(sbox), dbg_heading("DAC and tone"));
    gtk_box_append(GTK_BOX(sbox), mono_text(&c->sound_text));
    gtk_box_append(GTK_BOX(sbox), c->meter);
    gtk_box_append(GTK_BOX(sbox), dbg_heading("Sound register accesses ($DF00, $D800, $F7C0, $F7E0)"));
    gtk_box_append(GTK_BOX(sbox), snd_scroll);

    page = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(page), dbg_padded(box));
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(page), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    *card_root = page;
    *sound_root = dbg_padded(sbox);
    return c;
}

void dbg_card_free(DbgCard *c)
{
    g_free(c);
}
