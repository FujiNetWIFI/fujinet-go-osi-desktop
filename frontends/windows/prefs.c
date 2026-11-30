/*
 * The Preferences window: a tab per page -- Machine, Display & Audio, Input,
 * FujiNet -- over the same settings keys as the other frontends'
 * Preferences, so a machine configured in one comes up the same in another.
 * A Help button (and F1) opens the Help topic of the page showing.
 *
 * The picture shape, smoothing, the volume, the key mode, the gamepad
 * assignments and the controls apply at once. The machine, the card, the
 * display area and the host options (audio, gamepads, FujiNet) wait for the
 * window to close, which hands the main window one "dirty" flag so it
 * power-cycles once for the lot.
 *
 * Laid out in 96-dpi units through osi_scale() and rebuilt on WM_DPICHANGED;
 * each page is a set of children of the window shown or hidden under a tab
 * strip, so no page can paint over another.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "prefs.h"

#include <commctrl.h>
#include <shellapi.h>

#include "help/help_window.h"
#include "key_forward.h"
#include "resource.h"

#ifndef EM_SETCUEBANNER
#define EM_SETCUEBANNER 0x1501
#endif

#define PREFS_CLASS "FujiNetGoOsiPrefs"
#define PREFS_STYLE (WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN)
#define MAX_ITEMS 160

/* Layout, in 96-dpi units. */
#define CW 560              /* client width */
#define M 14                /* margin */
#define PAGE_H 412          /* the tallest page: Input */
#define ROW 22
#define HINT_IDLE "A key does one thing: giving it to a control takes it from the old one."

enum { PG_MACHINE, PG_DISPLAY, PG_INPUT, PG_FUJINET, PG_COUNT };

enum {
    IDC_TABS = 100, IDC_MACHINE, IDC_RAM, IDC_CPU_FAST, IDC_BASIC_FIXED, IDC_HAS630, IDC_S1_DAC,
    IDC_CARD, IDC_CARD_RAM, IDC_CARD_FLOPPY, IDC_BOOT_FUJI, IDC_ROMS,
    IDC_AREA, IDC_PHOSPHOR, IDC_ASPECT, IDC_SMOOTH, IDC_AUDIO, IDC_VOLUME,
    IDC_KEYMODE, IDC_GAMEPAD, IDC_PAD_LIST,
    IDC_PAD_PORT, IDC_CONTROLS, IDC_CLEAR, IDC_RESET_CONTROLS,
    IDC_FUJINET, IDC_EXTERNAL, IDC_EXT_ADDR, IDC_WEBUI,
    IDC_PREFS_HELP, IDC_PREFS_CLOSE
};

#define IDT_PADS 1
#define IDT_CAPTURE 2

/* The Help contexts, by page. */
static const char *const k_contexts[PG_COUNT] = {
    "prefs/Machine", "prefs/Display", "prefs/Input", "prefs/FujiNet"
};

typedef struct {
    HWND h;
    int page;               /* PG_*, or -1: always shown */
    int x, y, w, ht;        /* page-relative, 96 dpi */
    int bold;               /* a heading */
} item;

static HWND g_win, g_tabs, g_close, g_help;
static HWND g_pad_list, g_pad_port, g_ext_addr;
static HWND g_machine_combo, g_controls, g_hint, g_roms;
static item g_items[MAX_ITEMS];
static int g_nitems;
static int g_ctl_target[OSI_TARGET_COUNT];     /* the list's rows: valid targets only */
static int g_nctl;
static HFONT g_font, g_bold;
static int g_dpi = 96;
static osisession *g_session;
static osi_prefs_hooks g_hooks;
static int g_dirty;
static int g_page;
static unsigned g_pad_seen;
static int g_armed = -1;        /* the control waiting for a key or a pad button */
static int g_filling;

static int S(int v) { return osi_scale(v, g_dpi); }

/* ---- building -------------------------------------------------------------- */

static HWND add(const wchar_t *cls, const char *utf8, DWORD style, int page, int id,
                int x, int y, int w, int ht)
{
    wchar_t *text = osi_wide_dup(utf8 ? utf8 : "");
    HWND h;
    if (g_nitems >= MAX_ITEMS) { free(text); return NULL; }
    h = CreateWindowExW(0, cls, text ? text : L"", WS_CHILD | style, 0, 0, 10, 10, g_win,
                        (HMENU)(INT_PTR)id, GetModuleHandleA(NULL), NULL);
    free(text);
    g_items[g_nitems].h = h;
    g_items[g_nitems].page = page;
    g_items[g_nitems].x = x;
    g_items[g_nitems].y = y;
    g_items[g_nitems].w = w;
    g_items[g_nitems].ht = ht;
    g_items[g_nitems].bold = 0;
    g_nitems++;
    return h;
}

static HWND label(int page, const char *text, int x, int y, int w, int ht)
{
    return add(L"STATIC", text, SS_LEFT | SS_NOPREFIX, page, 0, x, y, w, ht);
}

static HWND heading(int page, const char *text, int y)
{
    HWND h = label(page, text, M, y, CW - 2 * M, 18);
    if (h) g_items[g_nitems - 1].bold = 1;
    return h;
}

static HWND checkbox(int page, int id, const char *text, int x, int y, int w, int on)
{
    HWND h = add(L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, page, id, x, y, w, 22);
    if (h) SendMessageW(h, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    return h;
}

static HWND button(int page, int id, const char *text, int x, int y, int w)
{
    return add(L"BUTTON", text, BS_PUSHBUTTON | WS_TABSTOP, page, id, x, y, w, 28);
}

static HWND combo(int page, int id, int x, int y, int w)
{
    return add(L"COMBOBOX", NULL, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, page, id, x, y, w, 220);
}

static void combo_add(HWND c, const char *text)
{
    wchar_t *w = osi_wide_dup(text);
    if (w) { SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)w); free(w); }
}

static void set_text(HWND h, const char *utf8)
{
    wchar_t cur[1024], *w = osi_wide_dup(utf8);
    if (!w) return;
    GetWindowTextW(h, cur, 1024);
    if (wcscmp(cur, w) != 0) SetWindowTextW(h, w);
    free(w);
}

/* ---- the machine page ---------------------------------------------------------- */

static int machine_selected(void)
{
    const int sel = (int)SendMessageA(g_machine_combo, CB_GETCURSEL, 0, 0);
    return sel >= 0 && sel < OSI_MACHINE_COUNT ? sel : OSI_MACHINE_C1P_SERIES2;
}

/* Options that belong to one series, and the card's, follow what is chosen. */
static void refresh_machine(void)
{
    const int series2 = machine_selected() == OSI_MACHINE_C1P_SERIES2;
    const int card = SendDlgItemMessageA(g_win, IDC_CARD, BM_GETCHECK, 0, 0) == BST_CHECKED;
    EnableWindow(GetDlgItem(g_win, IDC_HAS630), series2);
    EnableWindow(GetDlgItem(g_win, IDC_S1_DAC), !series2);
    EnableWindow(GetDlgItem(g_win, IDC_CARD_RAM), card);
    EnableWindow(GetDlgItem(g_win, IDC_CARD_FLOPPY), card);
    EnableWindow(GetDlgItem(g_win, IDC_BOOT_FUJI), card);
}

static void build_machine(void)
{
    static const wchar_t *const heads[4] = { L"ROM", L"File", L"Where", L"CRC" };
    static const int widths[4] = { 220, 110, 100, 90 };
    LVCOLUMNW col;
    HWND c;
    int y = 6, m, i;
    const int half = (CW - 2 * M) / 2;
    heading(PG_MACHINE, "Machine", y); y += 22;
    label(PG_MACHINE, "Applied by a power cycle when this window closes.", M, y, CW - 2 * M, 18); y += 26;
    label(PG_MACHINE, "Machine:", M, y + 3, 70, 18);
    g_machine_combo = combo(PG_MACHINE, IDC_MACHINE, M + 76, y, 320);
    for (m = 0; m < OSI_MACHINE_COUNT; m++)
        combo_add(g_machine_combo, osi_machine_name(m));
    {
        const int cur = osisession_get_int(g_session, "machine", OSI_MACHINE_C1P_SERIES2);
        SendMessageA(g_machine_combo, CB_SETCURSEL, (WPARAM)(cur >= 0 && cur < OSI_MACHINE_COUNT ? cur : 0), 0);
    }
    y += 30;
    label(PG_MACHINE, "RAM:", M, y + 3, 70, 18);
    c = combo(PG_MACHINE, IDC_RAM, M + 76, y, 100);
    combo_add(c, "4 KB");
    combo_add(c, "8 KB");
    SendMessageA(c, CB_SETCURSEL, osisession_get_int(g_session, "ram_kb", 8) == 4 ? 0 : 1, 0);
    y += 32;
    checkbox(PG_MACHINE, IDC_CPU_FAST, "1.97 MHz speed-up", M, y, half - 6, osisession_get_int(g_session, "cpu_fast", 0));
    checkbox(PG_MACHINE, IDC_CARD, "FujiNet card on J1", M + half, y, half, osisession_get_int(g_session, "card", 1));
    y += 24;
    checkbox(PG_MACHINE, IDC_BASIC_FIXED, "BASIC with the garbage-collection fix", M, y, half - 6,
             osisession_get_int(g_session, "basic_fixed", 0));
    checkbox(PG_MACHINE, IDC_CARD_RAM, "Card RAM, 24K", M + half, y, half, osisession_get_int(g_session, "card_ram", 1));
    y += 24;
    checkbox(PG_MACHINE, IDC_HAS630, "Model 630 colour/I/O expander", M, y, half - 6, osisession_get_int(g_session, "has630", 0));
    checkbox(PG_MACHINE, IDC_CARD_FLOPPY, "Card floppy, drives A and B", M + half, y, half,
             osisession_get_int(g_session, "card_floppy", 1));
    y += 24;
    checkbox(PG_MACHINE, IDC_S1_DAC, "Series I sound on the keyboard port", M, y, half - 6,
             osisession_get_int(g_session, "series1_dac", 0));
    checkbox(PG_MACHINE, IDC_BOOT_FUJI, "Boot FujiNet at power-on (answer D)", M + half, y, half,
             osisession_get_int(g_session, "boot_fujinet", 0));
    y += 32;
    label(PG_MACHINE, "Built-in ROMs", M, y, CW - 2 * M, 18);
    g_items[g_nitems - 1].bold = 1;
    y += 20;
    g_roms = add(WC_LISTVIEWW, NULL, LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER | WS_BORDER | WS_VSCROLL,
                 PG_MACHINE, IDC_ROMS, M, y, CW - 2 * M, 150);
    if (g_roms) {
        SendMessageW(g_roms, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        memset(&col, 0, sizeof col);
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        for (i = 0; i < 4; i++) {
            col.pszText = (wchar_t *)heads[i];
            col.cx = widths[i];
            SendMessageW(g_roms, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&col);
        }
        for (i = 0; i < osisession_rom_item_count(); i++) {
            const osi_rom_item *it = osisession_rom_item(i);
            char texts[4][64];
            LVITEMW lv;
            int k;
            snprintf(texts[0], sizeof texts[0], "%s", it->name);
            snprintf(texts[1], sizeof texts[1], "%s", it->file);
            snprintf(texts[2], sizeof texts[2], "%s", it->where);
            snprintf(texts[3], sizeof texts[3], "%08X", (unsigned)it->crc);
            memset(&lv, 0, sizeof lv);
            lv.mask = LVIF_TEXT;
            lv.iItem = i;
            lv.pszText = L"";
            SendMessageW(g_roms, LVM_INSERTITEMW, 0, (LPARAM)&lv);
            for (k = 0; k < 4; k++) {
                wchar_t w[64];
                MultiByteToWideChar(CP_UTF8, 0, texts[k], -1, w, 64);
                memset(&lv, 0, sizeof lv);
                lv.iSubItem = k;
                lv.pszText = w;
                SendMessageW(g_roms, LVM_SETITEMTEXTW, (WPARAM)i, (LPARAM)&lv);
            }
        }
    }
    refresh_machine();
}

/* ---- display and audio ----------------------------------------------------------- */

static void build_display(void)
{
    HWND c, t;
    int y = 6, i;
    heading(PG_DISPLAY, "Display and audio", y); y += 28;
    label(PG_DISPLAY, "Area:", M, y + 3, 80, 18);
    c = combo(PG_DISPLAY, IDC_AREA, M + 86, y, 260);
    for (i = 0; i < OSI_AREA_COUNT; i++)
        combo_add(c, osi_area_name(i));
    SendMessageA(c, CB_SETCURSEL, (WPARAM)osisession_get_int(g_session, "display_area", OSI_AREA_TV), 0);
    label(PG_DISPLAY, "(power cycle)", M + 354, y + 3, 180, 18);
    y += 34;
    label(PG_DISPLAY, "Phosphor:", M, y + 3, 80, 18);
    c = combo(PG_DISPLAY, IDC_PHOSPHOR, M + 86, y, 260);
    for (i = 0; i < OSI_PHOSPHOR_COUNT; i++)
        combo_add(c, osi_phosphor_name(i));
    SendMessageA(c, CB_SETCURSEL, (WPARAM)osisession_get_int(g_session, "phosphor", OSI_PHOSPHOR_WHITE), 0);
    label(PG_DISPLAY, "(power cycle; no 630 colour)", M + 354, y + 3, 180, 18);
    y += 34;
    label(PG_DISPLAY, "Shape:", M, y + 3, 80, 18);
    c = combo(PG_DISPLAY, IDC_ASPECT, M + 86, y, 260);
    combo_add(c, "TV shape");
    combo_add(c, "Square dots");
    SendMessageA(c, CB_SETCURSEL, osisession_get_int(g_session, "aspect", 0) == 0 ? 0 : 1, 0);
    y += 38;
    checkbox(PG_DISPLAY, IDC_SMOOTH, "Smooth scaling (off: sharp pixels)", M, y, 320,
             osisession_get_int(g_session, "smooth", 0));
    y += 40;
    checkbox(PG_DISPLAY, IDC_AUDIO, "Enable audio (applied when this window closes)", M, y, CW - 2 * M,
             osisession_get_int(g_session, "enable_audio", 1));
    y += 34;
    label(PG_DISPLAY, "Volume:", M, y + 4, 70, 18);
    t = add(L"msctls_trackbar32", NULL, TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP, PG_DISPLAY, IDC_VOLUME,
            M + 76, y, 320, 30);
    if (t) {
        SendMessageA(t, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
        SendMessageA(t, TBM_SETTICFREQ, 10, 0);
        SendMessageA(t, TBM_SETPOS, TRUE, (LPARAM)osisession_get_int(g_session, "volume", 100));
    }
}

/* ---- input ------------------------------------------------------------------------ */

static void refresh_pad_list(void)
{
    int i, n, sel;
    if (!g_pad_list) return;
    sel = (int)SendMessageA(g_pad_list, LB_GETCURSEL, 0, 0);
    SendMessageA(g_pad_list, LB_RESETCONTENT, 0, 0);
    n = osisession_gamepad_count(g_session);
    if (n == 0)
        SendMessageA(g_pad_list, LB_ADDSTRING, 0, (LPARAM)"(no gamepads connected)");
    for (i = 0; i < n; i++) {
        char name[128], line[220];
        wchar_t w[220];
        const int eff = osisession_gamepad_effective_port(g_session, i);
        osisession_gamepad_name(g_session, i, name, sizeof name);
        if (eff >= 0)
            snprintf(line, sizeof line, "%s  [player %d%s]", name, eff + 1,
                     osisession_gamepad_assignment(g_session, i) < 0 ? ", automatic" : "");
        else
            snprintf(line, sizeof line, "%s  [unused]", name);
        MultiByteToWideChar(CP_UTF8, 0, line, -1, w, 220);
        SendMessageW(g_pad_list, LB_ADDSTRING, 0, (LPARAM)w);
    }
    if (sel >= 0 && sel < n) {
        SendMessageA(g_pad_list, LB_SETCURSEL, (WPARAM)sel, 0);
        SendMessageA(g_pad_port, CB_SETCURSEL, (WPARAM)(osisession_gamepad_assignment(g_session, sel) + 1), 0);
    }
    g_pad_seen = osisession_gamepad_generation(g_session);
}

/* Every control with its key and gamepad button. */
static void fill_controls(void)
{
    int r;
    LVITEMW it;
    if (!g_controls) return;
    g_filling = 1;
    SendMessageW(g_controls, WM_SETREDRAW, FALSE, 0);
    if ((int)SendMessageW(g_controls, LVM_GETITEMCOUNT, 0, 0) == 0) {
        int t;
        g_nctl = 0;
        for (t = 0; t < OSI_TARGET_COUNT; t++)
            if (osi_target_valid(t)) g_ctl_target[g_nctl++] = t;
        memset(&it, 0, sizeof it);
        it.mask = LVIF_TEXT;
        for (r = 0; r < g_nctl; r++) {
            it.iItem = r;
            it.pszText = L"";
            SendMessageW(g_controls, LVM_INSERTITEMW, 0, (LPARAM)&it);
        }
    }
    for (r = 0; r < g_nctl; r++) {
        const int t = g_ctl_target[r];
        const osi_binding b = osisession_binding_get(g_session, t);
        char key[48] = "";
        const char *texts[3];
        int c;
        if (b.keysym) osisession_keysym_name(b.keysym, key, sizeof key);
        texts[0] = osi_target_name(t);
        texts[1] = key[0] ? key : "\xe2\x80\x94";
        texts[2] = b.button != OSI_PAD_BTN_NONE ? osi_pad_button_name(b.button) : "\xe2\x80\x94";
        for (c = 0; c < 3; c++) {
            wchar_t w[96];
            MultiByteToWideChar(CP_UTF8, 0, texts[c], -1, w, 96);
            memset(&it, 0, sizeof it);
            it.iSubItem = c;
            it.pszText = w;
            SendMessageW(g_controls, LVM_SETITEMTEXTW, (WPARAM)r, (LPARAM)&it);
        }
    }
    SendMessageW(g_controls, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_controls, NULL, TRUE);
    g_filling = 0;
}

static void set_hint(const char *text)
{
    set_text(g_hint, text);
}

static void disarm(const char *hint)
{
    g_armed = -1;
    KillTimer(g_win, IDT_CAPTURE);
    osisession_gamepad_capture_cancel(g_session);
    set_hint(hint);
}

static void arm(int target)
{
    char msg[200];
    if (target < 0 || target >= OSI_TARGET_COUNT || !osi_target_valid(target)) return;
    g_armed = target;
    osisession_gamepad_capture_begin(g_session);
    SetTimer(g_win, IDT_CAPTURE, 50, NULL);
    snprintf(msg, sizeof msg, "Press a key or a gamepad button for %s (Escape cancels).", osi_target_name(target));
    set_hint(msg);
    SetFocus(g_controls);
}

static void bound(const char *what, const char *stolen)
{
    char msg[300];
    if (stolen[0]) snprintf(msg, sizeof msg, "Bound %s (it was %s's).", what, stolen);
    else snprintf(msg, sizeof msg, "Bound %s.", what);
    disarm(msg);
    fill_controls();
}

static void build_input(void)
{
    LVCOLUMNW col;
    int y = 6, i;
    static const wchar_t *const heads[3] = { L"Control", L"Key", L"Gamepad" };
    static const int widths[3] = { 220, 150, 130 };
    heading(PG_INPUT, "Input", y); y += 24;
    label(PG_INPUT, "Keys:", M, y + 3, 40, 18);
    {
        HWND k = combo(PG_INPUT, IDC_KEYMODE, M + 46, y, 200);
        combo_add(k, "Typing: characters");
        combo_add(k, "Positional: games");
        SendMessageA(k, CB_SETCURSEL, osisession_key_mode(g_session) == OSI_KEYMODE_POSITIONAL ? 1 : 0, 0);
    }
    y += 30;
    checkbox(PG_INPUT, IDC_GAMEPAD, "Enable gamepads (applied when this window closes)", M, y, 400,
             osisession_get_int(g_session, "enable_gamepad", 1));
    y += 28;
    label(PG_INPUT, "Gamepads (select one, then choose its player):", M, y, CW - 2 * M, 18); y += 20;
    g_pad_list = add(L"LISTBOX", NULL, WS_VSCROLL | LBS_NOTIFY | WS_TABSTOP | WS_BORDER, PG_INPUT,
                     IDC_PAD_LIST, M, y, 400, 64);
    g_pad_port = combo(PG_INPUT, IDC_PAD_PORT, M + 410, y, 122);
    combo_add(g_pad_port, "Automatic");
    combo_add(g_pad_port, "Player 1");
    combo_add(g_pad_port, "Player 2");
    SendMessageA(g_pad_port, CB_SETCURSEL, 0, 0);
    y += 72;
    label(PG_INPUT, "Controls (choose one, then press its key or button):", M, y + 5, 340, 18);
    button(PG_INPUT, IDC_CLEAR, "Clear", CW - M - 176, y - 2, 60);
    button(PG_INPUT, IDC_RESET_CONTROLS, "Reset Controls", CW - M - 110, y - 2, 110);
    y += 30;
    g_controls = add(WC_LISTVIEWW, NULL, LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP | WS_BORDER |
                                          WS_VSCROLL, PG_INPUT, IDC_CONTROLS, M, y, CW - 2 * M, 150);
    if (g_controls) {
        SendMessageW(g_controls, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        memset(&col, 0, sizeof col);
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        for (i = 0; i < 3; i++) {
            col.pszText = (wchar_t *)heads[i];
            col.cx = widths[i];
            SendMessageW(g_controls, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&col);
        }
    }
    y += 156;
    g_hint = add(L"STATIC", HINT_IDLE, SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, PG_INPUT, 0, M, y, CW - 2 * M, 18);
}

/* ---- FujiNet ---------------------------------------------------------------------- */

static void build_fujinet(void)
{
    int y = 6;
    char line[300];
    HWND e;
    heading(PG_FUJINET, "FujiNet", y); y += 26;
    checkbox(PG_FUJINET, IDC_FUJINET, "Enable FujiNet (applied when this window closes)", M, y, CW - 2 * M,
             osisession_get_int(g_session, "enable_fujinet", 1));
    y += 28;
    checkbox(PG_FUJINET, IDC_EXTERNAL, "Use external FujiNet (applied when this window closes)", M, y, CW - 2 * M,
             osisession_get_int(g_session, "fujinet_external", 0));
    y += 32;
    label(PG_FUJINET, "Address:", M, y + 3, 70, 18);
    e = add(L"EDIT", osisession_get_str(g_session, "fujinet_external_addr", ""),
            ES_AUTOHSCROLL | WS_TABSTOP | WS_BORDER, PG_FUJINET, IDC_EXT_ADDR, M + 76, y, 240, 24);
    g_ext_addr = e;
    if (e) {
        SendMessageW(e, EM_SETCUEBANNER, FALSE, (LPARAM)L"127.0.0.1:11528");
        EnableWindow(e, osisession_get_int(g_session, "fujinet_external", 0) != 0);
    }
    label(PG_FUJINET, "host:port, or just a port", M + 326, y + 3, 200, 18);
    y += 40;
    if (osisession_fujinet_external(g_session))
        snprintf(line, sizeof line, "Web UI: FujiNet is external");
    else
        snprintf(line, sizeof line, "Web UI: %s", osisession_fujinet_webui_url(g_session));
    label(PG_FUJINET, line, M, y + 5, 360, 18);
    button(PG_FUJINET, IDC_WEBUI, "Open", CW - M - 100, y, 100);
}

/* ---- layout ------------------------------------------------------------------------ */

static void show_page(int page)
{
    int i;
    g_page = page;
    for (i = 0; i < g_nitems; i++)
        if (g_items[i].page >= 0)
            ShowWindow(g_items[i].h, g_items[i].page == page ? SW_SHOW : SW_HIDE);
    /* Help, F1 and Ctrl+Shift+H open the page's own */
    osi_help_set_context(g_win, k_contexts[page], 1);
}

/* Places everything at the current DPI and sizes the window to its
 * contents. */
static void layout(void)
{
    RECT want;
    int i, top;
    top = osi_place_tab_strip(g_tabs, 0, 0, S(CW)) + S(8);
    for (i = 0; i < g_nitems; i++) {
        const item *it = &g_items[i];
        if (!it->h) continue;
        MoveWindow(it->h, S(it->x), top + S(it->y), S(it->w), S(it->ht), TRUE);
    }
    if (g_controls) {
        static const int widths[3] = { 220, 150, 130 };
        int c;
        for (c = 0; c < 3; c++)
            SendMessageW(g_controls, LVM_SETCOLUMNWIDTH, (WPARAM)c, S(widths[c]));
    }
    if (g_roms) {
        static const int widths[4] = { 220, 110, 100, 90 };
        int c;
        for (c = 0; c < 4; c++)
            SendMessageW(g_roms, LVM_SETCOLUMNWIDTH, (WPARAM)c, S(widths[c]));
    }
    MoveWindow(g_help, S(M), top + S(PAGE_H) + S(6), S(100), S(28), TRUE);
    MoveWindow(g_close, S(CW) - S(M) - S(100), top + S(PAGE_H) + S(6), S(100), S(28), TRUE);
    SetRect(&want, 0, 0, S(CW), top + S(PAGE_H) + S(6) + S(28) + S(M));
    {
        const SIZE sz = osi_outer_size(g_win, want.right, want.bottom, FALSE);
        SetWindowPos(g_win, NULL, 0, 0, sz.cx, sz.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

/* The window's fonts at the current DPI: plain on every child, bold on the
 * headings. */
static void make_fonts(void)
{
    int i;
    if (g_font) DeleteObject(g_font);
    if (g_bold) DeleteObject(g_bold);
    g_font = osi_make_font(g_dpi, 0, FW_NORMAL, NULL);
    g_bold = osi_make_font(g_dpi, 0, FW_BOLD, NULL);
    osi_set_font_all(g_win, g_font);
    for (i = 0; i < g_nitems; i++)
        if (g_items[i].bold) SendMessageW(g_items[i].h, WM_SETFONT, (WPARAM)g_bold, TRUE);
}

/* ---- actions -------------------------------------------------------------------------- */

static void setting_from_checkbox(int id, const char *key, int def)
{
    const int on = SendDlgItemMessageA(g_win, id, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (osisession_get_int(g_session, key, def) != on) {
        osisession_set_int(g_session, key, on);
        g_dirty = 1;
    }
}

static void open_web_ui(void)
{
    if (osisession_fujinet_external(g_session)) {
        osi_message(g_win, "FujiNet is external: use the web UI of the instance this app dials.", "FujiNet",
                   MB_ICONINFORMATION | MB_OK);
        return;
    }
    if (!osisession_fujinet_running(g_session)) {
        osi_message(g_win, "FujiNet is not running.", "FujiNet", MB_ICONINFORMATION | MB_OK);
        return;
    }
    ShellExecuteA(g_win, "open", osisession_fujinet_webui_url(g_session), NULL, NULL, SW_SHOWNORMAL);
}

/* The external address is saved, and only if it is one; an invalid one with
 * the option on keeps the window open and says so when interactive. */
static int commit_address(int interactive)
{
    char addr[96], host[64];
    const char *old;
    int port;
    char *first = addr, *last;

    GetWindowTextA(g_ext_addr, addr, sizeof addr);
    while (*first == ' ' || *first == '\t') first++;
    memmove(addr, first, strlen(first) + 1);
    last = addr + strlen(addr);
    while (last > addr && (last[-1] == ' ' || last[-1] == '\t')) *--last = '\0';

    if (SendDlgItemMessageA(g_win, IDC_EXTERNAL, BM_GETCHECK, 0, 0) == BST_CHECKED &&
        osisession_parse_hostport(addr, host, sizeof host, &port) != 0) {
        if (!interactive) return 1;
        osi_message(g_win, "That is not an address:port.\n\nExample: 127.0.0.1:11528", "External FujiNet",
                   MB_ICONWARNING | MB_OK);
        TabCtrl_SetCurSel(g_tabs, PG_FUJINET);
        show_page(PG_FUJINET);
        SetFocus(g_ext_addr);
        return 0;
    }
    old = osisession_get_str(g_session, "fujinet_external_addr", "");
    if (osisession_parse_hostport(addr, host, sizeof host, &port) == 0 && strcmp(old, addr) != 0) {
        osisession_set_str(g_session, "fujinet_external_addr", addr);
        g_dirty = 1;
    }
    return 1;
}

static void on_command(int id, int code)
{
    switch (id) {
    case IDC_MACHINE:
        if (code == CBN_SELCHANGE) {
            const int m = machine_selected();
            if (osisession_get_int(g_session, "machine", OSI_MACHINE_C1P_SERIES2) != m) {
                osisession_set_int(g_session, "machine", m);
                g_dirty = 1;
            }
            refresh_machine();
        }
        break;
    case IDC_RAM:
        if (code == CBN_SELCHANGE) {
            const int kb = SendDlgItemMessageA(g_win, IDC_RAM, CB_GETCURSEL, 0, 0) == 0 ? 4 : 8;
            if (osisession_get_int(g_session, "ram_kb", 8) != kb) {
                osisession_set_int(g_session, "ram_kb", kb);
                g_dirty = 1;
            }
        }
        break;
    case IDC_CPU_FAST: setting_from_checkbox(id, "cpu_fast", 0); break;
    case IDC_BASIC_FIXED: setting_from_checkbox(id, "basic_fixed", 0); break;
    case IDC_HAS630: setting_from_checkbox(id, "has630", 0); break;
    case IDC_S1_DAC: setting_from_checkbox(id, "series1_dac", 0); break;
    case IDC_CARD: setting_from_checkbox(id, "card", 1); refresh_machine(); break;
    case IDC_CARD_RAM: setting_from_checkbox(id, "card_ram", 1); break;
    case IDC_CARD_FLOPPY: setting_from_checkbox(id, "card_floppy", 1); break;
    case IDC_BOOT_FUJI: setting_from_checkbox(id, "boot_fujinet", 0); break;
    case IDC_AREA:
    case IDC_PHOSPHOR:
        if (code == CBN_SELCHANGE) {
            const char *key = id == IDC_AREA ? "display_area" : "phosphor";
            const int v = (int)SendDlgItemMessageA(g_win, id, CB_GETCURSEL, 0, 0);
            if (v >= 0 && osisession_get_int(g_session, key, 0) != v) {
                osisession_set_int(g_session, key, v);
                g_dirty = 1;
            }
        }
        break;
    case IDC_KEYMODE:
        if (code == CBN_SELCHANGE)
            osisession_set_key_mode(g_session,
                SendDlgItemMessageA(g_win, IDC_KEYMODE, CB_GETCURSEL, 0, 0) == 1 ? OSI_KEYMODE_POSITIONAL
                                                                                 : OSI_KEYMODE_TYPING);
        break;
    case IDC_ASPECT:
        if (code == CBN_SELCHANGE) {
            osisession_set_int(g_session, "aspect",
                              SendDlgItemMessageA(g_win, IDC_ASPECT, CB_GETCURSEL, 0, 0) == 0 ? 0 : 1);
            if (g_hooks.display_changed) g_hooks.display_changed();
        }
        break;
    case IDC_SMOOTH:
        osisession_set_int(g_session, "smooth",
                          SendDlgItemMessageA(g_win, IDC_SMOOTH, BM_GETCHECK, 0, 0) == BST_CHECKED);
        if (g_hooks.display_changed) g_hooks.display_changed();
        break;
    case IDC_AUDIO: setting_from_checkbox(id, "enable_audio", 1); break;
    case IDC_GAMEPAD: setting_from_checkbox(id, "enable_gamepad", 1); break;
    case IDC_PAD_LIST:
        if (code == LBN_SELCHANGE) {
            const int sel = (int)SendMessageA(g_pad_list, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < osisession_gamepad_count(g_session))
                SendMessageA(g_pad_port, CB_SETCURSEL, (WPARAM)(osisession_gamepad_assignment(g_session, sel) + 1), 0);
        }
        break;
    case IDC_PAD_PORT:
        if (code == CBN_SELCHANGE) {
            const int sel = (int)SendMessageA(g_pad_list, LB_GETCURSEL, 0, 0);
            const int choice = (int)SendMessageA(g_pad_port, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < osisession_gamepad_count(g_session))
                osisession_gamepad_assign(g_session, sel, choice - 1);
            refresh_pad_list();
        }
        break;
    case IDC_CLEAR: {
        const int row = (int)SendMessageW(g_controls, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
        const int t = row >= 0 && row < g_nctl ? g_ctl_target[row] : -1;
        if (t >= 0) {
            char msg[200];
            osisession_binding_set_key(g_session, t, 0, NULL, 0);
            osisession_binding_set_button(g_session, t, OSI_PAD_BTN_NONE, NULL, 0);
            snprintf(msg, sizeof msg, "%s has no key or button now.", osi_target_name(t));
            disarm(msg);
            fill_controls();
        }
        break;
    }
    case IDC_RESET_CONTROLS:
        osisession_bindings_reset(g_session);
        disarm("Every control is back to its default.");
        fill_controls();
        break;
    case IDC_FUJINET: setting_from_checkbox(id, "enable_fujinet", 1); break;
    case IDC_EXTERNAL:
        setting_from_checkbox(id, "fujinet_external", 0);
        EnableWindow(g_ext_addr, SendDlgItemMessageA(g_win, IDC_EXTERNAL, BM_GETCHECK, 0, 0) == BST_CHECKED);
        break;
    case IDC_WEBUI: open_web_ui(); break;
    case IDC_PREFS_HELP: osi_help_for(g_win); break;
    default: break;
    }
}

/* ---- the window ----------------------------------------------------------------------- */

static LRESULT CALLBACK prefs_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_PREFS_CLOSE || LOWORD(wp) == IDCANCEL) {
            PostMessageA(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        if (LOWORD(wp) != IDOK) on_command(LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_NOTIFY: {
        const NMHDR *h = (const NMHDR *)lp;
        if (h->hwndFrom == g_tabs && h->code == (UINT)TCN_SELCHANGE) {
            show_page(TabCtrl_GetCurSel(g_tabs));
            return 0;
        }
        if (h->hwndFrom == g_controls && !g_filling) {
            if (h->code == (UINT)NM_CLICK || h->code == (UINT)NM_DBLCLK) {
                const NMITEMACTIVATE *ia = (const NMITEMACTIVATE *)lp;
                arm(ia->iItem >= 0 && ia->iItem < g_nctl ? g_ctl_target[ia->iItem] : -1);
                return 0;
            }
            if (h->code == (UINT)NM_RETURN ||
                (h->code == (UINT)LVN_KEYDOWN && ((const NMLVKEYDOWN *)lp)->wVKey == VK_RETURN)) {
                {
                    const int row = (int)SendMessageW(g_controls, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
                    arm(row >= 0 && row < g_nctl ? g_ctl_target[row] : -1);
                }
                return 0;
            }
        }
        break;
    }
    case WM_HSCROLL:
        if ((HWND)lp == GetDlgItem(hwnd, IDC_VOLUME))
            osisession_set_volume(g_session, (int)SendMessageA((HWND)lp, TBM_GETPOS, 0, 0));
        return 0;
    case WM_TIMER:
        if (wp == IDT_PADS && osisession_gamepad_generation(g_session) != g_pad_seen)
            refresh_pad_list();
        else if (wp == IDT_CAPTURE) {
            int button;
            if (g_armed < 0) {
                KillTimer(hwnd, IDT_CAPTURE);
            } else if (osisession_gamepad_capture_poll(g_session, &button)) {
                char stolen[128];
                const int target = g_armed;
                stolen[0] = '\0';
                osisession_binding_set_button(g_session, target, button, stolen, sizeof stolen);
                bound(osi_pad_button_name(button), stolen);
            }
        }
        return 0;
    case WM_ACTIVATE:
        /* the keyboard went elsewhere: nothing is waiting for a key */
        if (LOWORD(wp) == WA_INACTIVE && g_armed >= 0)
            disarm(HINT_IDLE);
        return 0;
    case WM_DPICHANGED:
        g_dpi = HIWORD(wp);
        make_fonts();
        layout();
        return 0;
    case WM_CLOSE:
        if (!commit_address(1)) return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY: {
        const int dirty = g_dirty;
        KillTimer(hwnd, IDT_PADS);
        KillTimer(hwnd, IDT_CAPTURE);
        if (g_armed >= 0) osisession_gamepad_capture_cancel(g_session);
        g_armed = -1;
        g_win = NULL;
        g_tabs = g_close = g_help = g_pad_list = g_pad_port = g_ext_addr = g_machine_combo = NULL;
        g_controls = g_hint = g_roms = NULL;
        g_nitems = g_nctl = 0;
        g_dirty = 0;
        if (g_font) DeleteObject(g_font);
        if (g_bold) DeleteObject(g_bold);
        g_font = g_bold = NULL;
        if (g_hooks.closed) g_hooks.closed(dirty);
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void osi_prefs_show(HWND parent, osisession *session, const osi_prefs_hooks *hooks)
{
    static int registered;
    static const char *const names[PG_COUNT] = { "Machine", "Display && Audio", "Input", "FujiNet" };
    HINSTANCE inst = GetModuleHandleA(NULL);
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES };
    int i;

    if (g_win) {
        SetForegroundWindow(g_win);
        return;
    }
    g_session = session;
    g_hooks = *hooks;
    InitCommonControlsEx(&icc);
    if (!registered) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof wc);
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = prefs_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"" PREFS_CLASS;
        wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(IDI_APPICON));
        registered = RegisterClassExW(&wc) != 0;
    }
    g_dpi = osi_window_dpi(parent);
    g_nitems = g_nctl = 0;
    g_dirty = 0;
    g_armed = -1;
    g_win = CreateWindowExW(WS_EX_CONTROLPARENT, L"" PREFS_CLASS, L"Preferences", PREFS_STYLE,
                            CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, parent, NULL, inst, NULL);
    if (!g_win) return;

    g_tabs = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
                             0, 0, 10, 10, g_win, (HMENU)(INT_PTR)IDC_TABS, inst, NULL);
    for (i = 0; i < PG_COUNT; i++) {
        TCITEMW ti;
        wchar_t *w = osi_wide_dup(names[i]);
        memset(&ti, 0, sizeof ti);
        ti.mask = TCIF_TEXT;
        ti.pszText = w;
        SendMessageW(g_tabs, TCM_INSERTITEMW, (WPARAM)i, (LPARAM)&ti);
        free(w);
    }
    build_machine();
    build_display();
    build_input();
    build_fujinet();
    g_help = CreateWindowExW(0, L"BUTTON", L"Help", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                             0, 0, 10, 10, g_win, (HMENU)(INT_PTR)IDC_PREFS_HELP, inst, NULL);
    g_close = CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                              0, 0, 10, 10, g_win, (HMENU)(INT_PTR)IDC_PREFS_CLOSE, inst, NULL);
    /* the tab strip first in creation order, last in z-order: with
     * WS_CLIPSIBLINGS it never paints over a page */
    SetWindowPos(g_tabs, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    make_fonts();
    refresh_pad_list();
    fill_controls();
    TabCtrl_SetCurSel(g_tabs, PG_MACHINE);
    show_page(PG_MACHINE);
    layout();
    SetTimer(g_win, IDT_PADS, 500, NULL);
    ShowWindow(g_win, SW_SHOW);
}

void osi_prefs_abandon(void)
{
    if (!g_win) return;
    g_hooks.closed = NULL;
    commit_address(0);
    DestroyWindow(g_win);
}

void osi_prefs_gamepads_changed(void)
{
    if (g_win) refresh_pad_list();
}

/* Keys while a control waits for one: the next key is the binding (Escape
 * cancels), not a dialog key. */
static int capture_key(MSG *msg)
{
    const int down = msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN;
    if (g_armed < 0) return 0;
    switch (msg->message) {
    case WM_CHAR: case WM_SYSCHAR: case WM_KEYUP: case WM_SYSKEYUP:
        return 1;
    default:
        break;
    }
    if (!down) return 0;
    if (msg->lParam & (1 << 30)) return 1;
    if (msg->wParam == VK_ESCAPE) {
        disarm(HINT_IDLE);
        return 1;
    }
    {
        const uint32_t ks = osi_keysym_from_msg(msg->wParam, msg->lParam);
        char stolen[128], name[32];
        if (!ks) return 1;                  /* nothing to call it: keep waiting */
        stolen[0] = '\0';
        osisession_binding_set_key(g_session, g_armed, ks, stolen, sizeof stolen);
        osisession_keysym_name(ks, name, sizeof name);
        bound(name, stolen);
    }
    return 1;
}

int osi_prefs_pretranslate(MSG *msg)
{
    if (!g_win || !msg->hwnd || (msg->hwnd != g_win && !IsChild(g_win, msg->hwnd))) return 0;
    if (capture_key(msg)) return 1;
    /* F1 and the Ctrl shortcuts (Ctrl+Shift+H, Help) are the app's, not a dialog's */
    if ((msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN) &&
        (msg->wParam == VK_F1 || GetKeyState(VK_CONTROL) < 0))
        return 0;
    return IsDialogMessageW(g_win, msg) ? 1 : 0;
}
