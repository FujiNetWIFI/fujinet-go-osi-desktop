/*
 * FujiNet Go OSI -- the Windows (Win32) frontend.
 *
 * No toolkit: a plain window, a menu bar and a status bar, with the picture a
 * child window drawn by display.c (Direct3D 11, GDI as the fallback). That
 * keeps the artifact a folder you copy rather than a runtime hunt.
 *
 * Three Windows-specific things are load bearing:
 *
 *   The display's render thread is this platform's frame clock: it feeds each
 *   vblank to the core (display.c). There is no GdkFrameClock here, and a
 *   plain timer would beat against the panel.
 *
 *   WM_ACTIVATE releases every held key. Alt-tabbing away mid-game and coming
 *   back to a stick still pushed is the classic symptom of not doing this, and
 *   Windows is where it happens most, because the WM eats the key-up.
 *
 *   A system key (WM_SYSKEYDOWN) is passed to the session and swallowed only
 *   when it is bound (none is by default): Alt+F4, the menu mnemonics and
 *   Alt+Esc stay Windows'.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osisession.h"
#include "controllers/controllers_window.h"
#include "debugger/dbg_window.h"
#include "display.h"
#include "fujilog.h"
#include "help/help_window.h"
#include "import.h"
#include "key_forward.h"
#include "prefs.h"
#include "resource.h"
#include "win_common.h"

#define WIN_CLASS "FujiNetGoOsi"
#define APP_TITLE "FujiNet Go OSI"
#define APP_TITLE_W L"FujiNet Go OSI"
#define INSTANCE_MUTEX "Local\\FujiNetGoOsi.Instance"

/* How long a notice (a gamepad hot-plug, Preferences applying) stays in the
 * status bar. */
#define NOTICE_MS 4000

/* The status bar's first part: the FujiNet link dot. */
#define DOT_PART_W 22
/* the other parts, in 96-dpi units, from the right: paste, tape, keys, SHIFT LOCK */
enum { PART_DOT, PART_TEXT, PART_SHIFT, PART_KEYS, PART_TAPE, PART_PASTE, PART_COUNT };

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

static osisession *g_session;
static HWND g_hwnd, g_display, g_statusbar;
static int g_aspect = 1, g_smooth = 0, g_fullscreen = 0;    /* the TV's shape on */
static int g_area = -1;          /* the display area the window was last sized for */
static WINDOWPLACEMENT g_placement;
static int g_sysact_down[OSI_SYSACT_COUNT];
static unsigned g_pad_generation;
static char g_notice[640];
static DWORD g_notice_until;
static HBRUSH g_accent_brush;
static int g_importing;          /* Import Disk to SD is up: its Help button is ours */

static void update_status(void);
static void sync_menu_checks(void);
static void layout_children(void);
static void layout_status_parts(void);

/* ---- small helpers -------------------------------------------------------- */

static int S(int v) { return osi_scale(v, osi_window_dpi(g_hwnd)); }

static int env_on(const char *name)
{
    const char *env = getenv(name);
    return env && *env && *env != '0';
}

static void notice(const char *text)
{
    snprintf(g_notice, sizeof g_notice, "%s", text);
    g_notice_until = GetTickCount() + NOTICE_MS;
    update_status();
}

/* ---- layout: picture, status bar --------------------------------------- */

static int statusbar_height(void)
{
    RECT r;
    if (!g_statusbar || !IsWindowVisible(g_statusbar)) return 0;
    GetWindowRect(g_statusbar, &r);
    return r.bottom - r.top;
}

/* The status bar's parts, right-aligned: dot, text, SHIFT LOCK, key mode,
 * tape, paste progress. */
static void layout_status_parts(void)
{
    RECT rc;
    int right[PART_COUNT], x, dpi;
    if (!g_statusbar) return;
    GetClientRect(g_hwnd, &rc);
    dpi = osi_window_dpi(g_hwnd);
    x = rc.right - osi_scale(24, dpi);               /* the size grip */
    right[PART_PASTE] = x;
    x -= osi_scale(120, dpi);  right[PART_TAPE] = x;
    x -= osi_scale(170, dpi);  right[PART_KEYS] = x;
    x -= osi_scale(80, dpi);   right[PART_SHIFT] = x;
    x -= osi_scale(90, dpi);   right[PART_TEXT] = x;
    right[PART_DOT] = osi_scale(DOT_PART_W, dpi);
    if (right[PART_TEXT] < right[PART_DOT] + osi_scale(120, dpi)) {
        /* too narrow for everything: the text keeps what is left */
        int base = right[PART_DOT] + osi_scale(120, dpi);
        right[PART_TEXT] = base;
        right[PART_SHIFT] = base + osi_scale(90, dpi);
        right[PART_KEYS] = right[PART_SHIFT] + osi_scale(80, dpi);
        right[PART_TAPE] = right[PART_KEYS] + osi_scale(170, dpi);
        right[PART_PASTE] = right[PART_TAPE] + osi_scale(120, dpi);
    }
    SendMessageA(g_statusbar, SB_SETPARTS, PART_COUNT, (LPARAM)right);
}

/* The picture fills the client area above the status bar. */
static void layout_children(void)
{
    RECT rc;
    int bottom;
    if (!g_display) return;
    GetClientRect(g_hwnd, &rc);
    bottom = rc.bottom - statusbar_height();
    if (bottom < 0) bottom = 0;
    MoveWindow(g_display, 0, 0, rc.right, bottom, TRUE);
}

/* ---- the machine ----------------------------------------------------------------- */

static void read_display_settings(void);

/* Power-cycle with the current settings: the session decides whether that is
 * a power cycle of the console alone or a restart of FujiNet, audio and the
 * gamepads with it. */
static void restart_session(void)
{
    if (osisession_restart(g_session) != 0)
        osi_message(g_hwnd, osisession_last_error(g_session), "Could not start", MB_ICONWARNING | MB_OK);
    read_display_settings();        /* a new machine can be another shape */
    osi_controllers_window_refresh();
    update_status();
}

static void run_sysaction(int sa)
{
    switch (sa) {
    case OSI_SYSACT_POWER_CYCLE:
        restart_session();
        break;
    case OSI_SYSACT_DEBUG_STOP:
        /* Showing the debugger attaches it, and attaching stops the machine. */
        osi_debugger_show(g_hwnd, g_session);
        break;
    default: break;
    }
}

/* SHIFT LOCK is a latch: a press toggles it. */
static void toggle_shift_lock(void)
{
    osisession_press(g_session, OSI_TARGET_SHIFT_LOCK, 1);
    osisession_press(g_session, OSI_TARGET_SHIFT_LOCK, 0);
}

/* Dropped files, or one named on the command line: a disk image goes to the
 * SD folder, a cassette file plays, anything else is copied to the SD folder
 * for CONFIG to mount. */
static void load_media(const char *const *paths, int n)
{
    char note[600];
    if (osi_import_dropped(g_hwnd, g_session, paths, n, note, sizeof note) > 0 && note[0])
        notice(note);
}

/* ---- the clipboard ------------------------------------------------------------ */

static void copy_screen_text(void)
{
    static char text[16384];
    wchar_t *wide;
    size_t n = 0, nl = 0;
    HGLOBAL mem;
    int len = osisession_screen_text(g_session, text, sizeof text);
    if (len <= 0) return;
    for (const char *p = text; *p; p++) nl += *p == '\n';
    wide = osi_wide_dup(text);
    if (!wide) return;
    mem = GlobalAlloc(GMEM_MOVEABLE, (wcslen(wide) + nl + 1) * sizeof(wchar_t));
    if (mem) {
        wchar_t *dst = GlobalLock(mem);
        for (const wchar_t *p = wide; *p; p++) {
            if (*p == L'\n') dst[n++] = L'\r';
            dst[n++] = *p;
        }
        dst[n] = 0;
        GlobalUnlock(mem);
        if (OpenClipboard(g_hwnd)) {
            EmptyClipboard();
            if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
            CloseClipboard();
        } else {
            GlobalFree(mem);
        }
    }
    free(wide);
}

static void paste_clipboard(void)
{
    HANDLE h;
    if (!OpenClipboard(g_hwnd)) return;
    h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t *w = GlobalLock(h);
        if (w) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
            char *utf8 = n > 0 ? malloc((size_t)n) : NULL;
            if (utf8) {
                WideCharToMultiByte(CP_UTF8, 0, w, -1, utf8, n, NULL, NULL);
                osisession_paste(g_session, utf8);
                free(utf8);
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
}

/* ---- the cassette -------------------------------------------------------------- */

static void tape_play(void)
{
    char path[MAX_PATH];
    if (!osi_pick_tape(g_hwnd, path, sizeof path)) return;
    if (osisession_tape_play(g_session, path) != 0)
        osi_message(g_hwnd, osisession_last_error(g_session), "Could not play", MB_ICONWARNING | MB_OK);
    update_status();
}

static void tape_save(void)
{
    char path[MAX_PATH];
    if (!osi_pick_tape_save(g_hwnd, path, sizeof path)) return;
    if (osisession_tape_save(g_session, path) != 0)
        osi_message(g_hwnd, osisession_last_error(g_session), "Could not save", MB_ICONWARNING | MB_OK);
    else
        notice("Recording saved");
}

/* ---- status ------------------------------------------------------------------------- */

static void set_text_utf8(HWND h, const char *text, int statusbar)
{
    wchar_t w[512];
    MultiByteToWideChar(CP_UTF8, 0, text, -1, w, 512);
    if (statusbar) SendMessageW(h, SB_SETTEXTW, 1, (LPARAM)w);   /* part 1: the text */
    else SetWindowTextW(h, w);
}

static void set_part(int part, const char *text)
{
    wchar_t w[1024];
    static char last[PART_COUNT][1024];
    if (strcmp(last[part], text) == 0) return;
    snprintf(last[part], sizeof last[part], "%s", text);
    MultiByteToWideChar(CP_UTF8, 0, text, -1, w, 1024);
    SendMessageW(g_statusbar, SB_SETTEXTW, (WPARAM)part, (LPARAM)w);
}

static void update_status(void)
{
    char st[160], line[700], tape[96], paste[48];
    osi_tape_state ts;
    int pending;

    if (!osisession_is_running(g_session)) {
        set_text_utf8(g_hwnd, APP_TITLE " \xe2\x80\x94 stopped", 0);
        snprintf(st, sizeof st, "stopped");
    } else {
        set_text_utf8(g_hwnd, APP_TITLE, 0);
        st[0] = '\0';
        osisession_card_status(g_session, st, sizeof st);
    }
    if (!g_statusbar) return;
    /* Part 0 is the link dot, drawn in WM_DRAWITEM from this item data. */
    SendMessageA(g_statusbar, SB_SETTEXTA, SBT_OWNERDRAW | PART_DOT,
                 (LPARAM)(osisession_card_link_up(g_session) == 1));
    if (g_notice[0] && GetTickCount() < g_notice_until) {
        snprintf(line, sizeof line, "%s", g_notice);
    } else {
        g_notice[0] = '\0';
        snprintf(line, sizeof line, "FujiNet: %s%s", st,
                 osisession_fujinet_external(g_session) ? " (external)"
                 : osisession_fujinet_running(g_session) ? "" : " (runtime not running)");
    }
    set_part(PART_TEXT, line);
    set_part(PART_SHIFT, osisession_shift_lock(g_session) ? "SHIFT LOCK" : "");
    set_part(PART_KEYS, osisession_key_mode(g_session) == OSI_KEYMODE_POSITIONAL ? "Positional" : "Typing");
    osisession_tape_state(g_session, &ts);
    tape[0] = '\0';
    if (ts.playing) snprintf(tape, sizeof tape, "Tape: playing %u/%u", (unsigned)ts.pos, (unsigned)ts.len);
    else if (ts.recording) snprintf(tape, sizeof tape, "Tape: recording %u bytes", (unsigned)ts.recorded);
    else if (ts.recorded) snprintf(tape, sizeof tape, "Tape: %u bytes recorded", (unsigned)ts.recorded);
    set_part(PART_TAPE, tape);
    pending = osisession_paste_pending(g_session);
    paste[0] = '\0';
    if (pending > 0) snprintf(paste, sizeof paste, "Pasting: %d left", pending);
    set_part(PART_PASTE, paste);
}

/* The link dot: the accent while the card's link to FujiNet is up, grey
 * otherwise. */
static void draw_status_dot(const DRAWITEMSTRUCT *di)
{
    const int up = di->itemData != 0;
    const int size = S(10);
    RECT r = di->rcItem;
    const int x = r.left + ((r.right - r.left) - size) / 2;
    const int y = r.top + ((r.bottom - r.top) - size) / 2;
    HGDIOBJ oldb = SelectObject(di->hDC, up ? (HGDIOBJ)g_accent_brush : GetStockObject(GRAY_BRUSH));
    HGDIOBJ oldp = SelectObject(di->hDC, GetStockObject(NULL_PEN));
    Ellipse(di->hDC, x, y, x + size + 1, y + size + 1);
    SelectObject(di->hDC, oldp);
    SelectObject(di->hDC, oldb);
}

/* Gamepad hot-plug: the session bumps a generation on every add/remove and
 * keeps the last event as text; show it for a few seconds. */
static void poll_gamepads(void)
{
    const unsigned gen = osisession_gamepad_generation(g_session);
    char text[160];
    if (gen == g_pad_generation) return;
    g_pad_generation = gen;
    if (osisession_gamepad_last_event(g_session, text, sizeof text) > 0)
        notice(text);
    osi_controllers_window_refresh();
    osi_prefs_gamepads_changed();
}

/* ---- menu ----------------------------------------------------------------------------- */

static void sync_machine_menu(void)
{
    HMENU m = GetMenu(g_hwnd);
    osi_tape_state ts;
    if (!m) return;
    CheckMenuItem(m, IDM_PAUSE, MF_BYCOMMAND | (osisession_is_paused(g_session) ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(m, IDM_SHIFT_LOCK, MF_BYCOMMAND | (osisession_shift_lock(g_session) ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuRadioItem(m, IDM_KEYS_TYPING, IDM_KEYS_POSITION,
                       osisession_key_mode(g_session) == OSI_KEYMODE_POSITIONAL ? IDM_KEYS_POSITION : IDM_KEYS_TYPING,
                       MF_BYCOMMAND);
    osisession_tape_state(g_session, &ts);
    EnableMenuItem(m, IDM_TAPE_STOP, MF_BYCOMMAND | (ts.playing || ts.recording ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(m, IDM_TAPE_SAVE, MF_BYCOMMAND | (ts.recorded && !ts.recording ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(m, IDM_TAPE_RECORD, MF_BYCOMMAND | (ts.recording ? MF_GRAYED : MF_ENABLED));
    EnableMenuItem(m, IDM_PASTE_CANCEL, MF_BYCOMMAND | (osisession_paste_pending(g_session) > 0 ? MF_ENABLED : MF_GRAYED));
}

static void sync_menu_checks(void)
{
    sync_machine_menu();
}

static void build_menu(HWND hwnd)
{
    HMENU bar = CreateMenu();
    HMENU file = CreatePopupMenu();
    HMENU tape = CreatePopupMenu();
    HMENU edit = CreatePopupMenu();
    HMENU machine = CreatePopupMenu();
    HMENU view = CreatePopupMenu();
    HMENU fuji = CreatePopupMenu();
    HMENU help = CreatePopupMenu();

    AppendMenuA(tape, MF_STRING, IDM_TAPE_PLAY, "&Play Tape...");
    AppendMenuA(tape, MF_STRING, IDM_TAPE_RECORD, "&Record");
    AppendMenuA(tape, MF_STRING, IDM_TAPE_STOP, "S&top");
    AppendMenuA(tape, MF_STRING, IDM_TAPE_SAVE, "&Save Recording...");

    AppendMenuA(file, MF_STRING, IDM_IMPORT_DISK, "&Import Disk to SD...\tCtrl+Shift+I");
    AppendMenuA(file, MF_STRING, IDM_OPEN_SD, "Open &SD Folder");
    AppendMenuA(file, MF_SEPARATOR, 0, NULL);
    AppendMenuA(file, MF_POPUP, (UINT_PTR)tape, "&Cassette");
    AppendMenuA(file, MF_SEPARATOR, 0, NULL);
    AppendMenuA(file, MF_STRING, IDM_EXIT, "E&xit\tCtrl+Shift+Q");

    AppendMenuA(edit, MF_STRING, IDM_COPY_TEXT, "&Copy Screen Text\tCtrl+Shift+C");
    AppendMenuA(edit, MF_STRING, IDM_PASTE, "&Paste\tCtrl+Shift+V");
    AppendMenuA(edit, MF_STRING, IDM_PASTE_CANCEL, "Cancel Pa&ste");

    AppendMenuA(machine, MF_STRING, IDM_BREAK, "&Break\tPause");
    AppendMenuA(machine, MF_STRING, IDM_POWER_CYCLE, "Power &Cycle\tCtrl+Shift+R");
    AppendMenuA(machine, MF_STRING, IDM_PAUSE, "&Pause");
    AppendMenuA(machine, MF_STRING, IDM_SHIFT_LOCK, "SHIFT &LOCK");
    AppendMenuA(machine, MF_SEPARATOR, 0, NULL);
    AppendMenuA(machine, MF_STRING, IDM_KEYS_TYPING, "&Typing keys");
    AppendMenuA(machine, MF_STRING, IDM_KEYS_POSITION, "P&ositional keys");
    AppendMenuA(machine, MF_SEPARATOR, 0, NULL);
    AppendMenuA(machine, MF_STRING, IDM_SETTINGS, "Pre&ferences...\tCtrl+,");

    AppendMenuA(view, MF_STRING, IDM_CONTROLLERS, "&Controllers\tF9");
    AppendMenuA(view, MF_STRING, IDM_DEBUGGER, "&Debugger\tF12");
    AppendMenuA(view, MF_STRING, IDM_FULLSCREEN, "&Full Screen\tF11");

    AppendMenuA(fuji, MF_STRING, IDM_FUJINET_CONFIG, "Open &Web UI");
    AppendMenuA(fuji, MF_STRING, IDM_FUJINET_LOG, "Console &Log");
    AppendMenuA(fuji, MF_STRING, IDM_FUJINET_RESTART, "&Restart FujiNet");

    AppendMenuA(help, MF_STRING, IDM_HELP, APP_TITLE " &Help\tF1");
    AppendMenuA(help, MF_SEPARATOR, 0, NULL);
    AppendMenuA(help, MF_STRING, IDM_ABOUT, "&About " APP_TITLE);

    AppendMenuA(bar, MF_POPUP, (UINT_PTR)file, "&File");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)edit, "&Edit");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)machine, "&Machine");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)view, "&View");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)fuji, "F&ujiNet");
    AppendMenuA(bar, MF_POPUP, (UINT_PTR)help, "&Help");
    SetMenu(hwnd, bar);
    sync_machine_menu();
}

/* ---- Preferences glue -------------------------------------------------------------------- */

/* The client size the picture wants for the display area: three times the
 * frame in height (two for the tallest), at the chosen shape, at dpi. */
static void picture_size(int dpi, int *cw, int *ch)
{
    static const int heights[OSI_AREA_COUNT] = { 192, 224, 256 };
    const int area = osisession_get_int(g_session, "display_area", 0);
    const int fh = heights[area >= 0 && area < OSI_AREA_COUNT ? area : 0];
    const int h = fh * 3 <= 672 ? fh * 3 : fh * 2;
    int num = 4, den = 3;
    osisession_display_aspect(area, !g_aspect, &num, &den);
    *cw = osi_scale((int)((double)h * num / (den ? den : 1) + 0.5), dpi);
    *ch = osi_scale(h, dpi);
}

/* The window follows a new display area: its client becomes the picture's
 * size again (not when it is full screen, maximized or minimized). */
static void resize_for_picture(void)
{
    int cw, ch;
    SIZE outer;
    RECT r;
    if (g_fullscreen || IsZoomed(g_hwnd) || IsIconic(g_hwnd)) return;
    picture_size(osi_window_dpi(g_hwnd), &cw, &ch);
    outer = osi_outer_size(g_hwnd, cw, ch + statusbar_height(), TRUE);
    GetWindowRect(g_hwnd, &r);
    SetWindowPos(g_hwnd, NULL, r.left, r.top, outer.cx, outer.cy, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* The picture options live in the settings: Preferences writes them and says
 * so. */
static void read_display_settings(void)
{
    const int area = osisession_get_int(g_session, "display_area", 0);
    const int aspect = osisession_get_int(g_session, "aspect", 0) == 0;
    const int changed = area != g_area || aspect != g_aspect;
    g_aspect = aspect;
    g_smooth = osisession_get_int(g_session, "smooth", 0) != 0;
    osi_display_set_options(g_aspect, g_smooth);
    if (changed && g_area >= 0) {
        g_area = area;
        resize_for_picture();
    }
    g_area = area;
    sync_menu_checks();
}

static void prefs_closed(int dirty)
{
    if (!dirty) return;
    restart_session();
    notice("Preferences applied: the console was power-cycled");
}

static void show_prefs(void)
{
    static const osi_prefs_hooks hooks = { read_display_settings, prefs_closed };
    osi_prefs_show(g_hwnd, g_session, &hooks);
}

static void open_web_ui(HWND owner)
{
    if (osisession_fujinet_external(g_session)) {
        osi_message(owner, "FujiNet is external: use the web UI of the instance this app dials.", "FujiNet",
                   MB_ICONINFORMATION | MB_OK);
        return;
    }
    if (!osisession_fujinet_running(g_session)) {
        osi_message(owner, "FujiNet is not running.", "FujiNet", MB_ICONINFORMATION | MB_OK);
        return;
    }
    ShellExecuteA(owner, "open", osisession_fujinet_webui_url(g_session), NULL, NULL, SW_SHOWNORMAL);
}

static void show_log(void)
{
    if (osisession_fujinet_external(g_session)) {
        osi_message(g_hwnd, "FujiNet is external: its console output is in the process that is running it.",
                   "FujiNet", MB_ICONINFORMATION | MB_OK);
        return;
    }
    osi_fujilog_show(g_hwnd, g_session);
}

static void show_about(void)
{
    osi_message(g_hwnd,
        APP_TITLE " " OSI_VERSION_STRING "\n"
        "An Ohio Scientific Challenger 1P with the FujiNet card on J1\n\n"
        "The Model 600 board, its 6502, the Model 630 expander and the\n"
        "Model 610 floppy controller are modelled on MAME's OSI driver\n"
        "(GPL-2.0+ / BSD-3-Clause). The FujiNet firmware (GPL-3.0+) runs\n"
        "inside the app. The C1P's ROMs are built in.\n\n"
        "Copyright \xc2\xa9 2026 Thomas Cherryhomes \xe2\x80\x94 GPL-3.0-or-later\n"
        "https://fujinet.online/\n"
        "Issues: https://github.com/FujiNetWIFI/fujinet-go-osi-desktop/issues",
        "About " APP_TITLE, MB_ICONINFORMATION | MB_OK);
}

/* ---- window ---------------------------------------------------------------------------------- */

static void toggle_fullscreen(HWND hwnd)
{
    DWORD style = GetWindowLong(hwnd, GWL_STYLE);
    if (!g_fullscreen) {
        MONITORINFO mi;
        memset(&mi, 0, sizeof mi);
        mi.cbSize = sizeof mi;
        g_placement.length = sizeof g_placement;
        GetWindowPlacement(hwnd, &g_placement);
        if (GetMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLong(hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetMenu(hwnd, NULL);
            ShowWindow(g_statusbar, SW_HIDE);
            g_fullscreen = 1;
            SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    } else {
        SetWindowLong(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        build_menu(hwnd);
        ShowWindow(g_statusbar, SW_SHOW);
        g_fullscreen = 0;
        SetWindowPlacement(hwnd, &g_placement);
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    layout_children();
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg >= 0xC000 && msg == osi_import_help_msg() && g_importing) {
        osi_help_show(hwnd, "import-sd");
        return 0;
    }
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        if (g_statusbar) SendMessageA(g_statusbar, WM_SIZE, 0, 0);
        layout_status_parts();
        layout_children();
        /* minimized: nothing to draw, so the render thread sleeps (the
         * machine, the audio and FujiNet run on) */
        osi_display_set_active(wp != SIZE_MINIMIZED);
        return 0;
    case WM_DRAWITEM:
        if (wp == IDC_STATUSBAR) { draw_status_dot((const DRAWITEMSTRUCT *)lp); return TRUE; }
        break;
    case WM_INITMENUPOPUP:
        sync_machine_menu();
        break;
    case WM_ENTERMENULOOP:
        /* The menu takes the keyboard: whatever was held lets go now rather
         * than staying down until the key is pressed again. */
        osisession_release_all(g_session);
        memset(g_sysact_down, 0, sizeof g_sysact_down);
        break;
    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)lp;
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    /* WM_SYSKEY* as well: Windows reports Alt -- and every key pressed while
     * it is down -- as a system key. One that drives the console (a bound
     * key) is the console's; the rest (Alt+F4, the menu mnemonics, Alt+Esc)
     * stay Windows'. */
    case WM_KEYDOWN: case WM_SYSKEYDOWN: {
        uint32_t ks;
        int sa;
        const int repeat = (lp & (1 << 30)) != 0;
        if (osi_controllers_map_key(msg, wp, lp)) return 0;
        if (wp == VK_F9) { if (!repeat) osi_controllers_window_toggle(hwnd, g_session); return 0; }
        if (wp == VK_F12) { if (!repeat) osi_debugger_toggle(hwnd, g_session); return 0; }
        if (wp == VK_F11) { if (!repeat) toggle_fullscreen(hwnd); return 0; }
        if (msg == WM_KEYDOWN && osi_app_key(wp)) {
            /* Ctrl+Shift+H and F1 are the Help's, taken before the message reaches here */
            if (repeat) return 0;
            if (GetKeyState(VK_SHIFT) & 0x8000) {
                switch (wp) {
                case 'I': PostMessage(hwnd, WM_COMMAND, IDM_IMPORT_DISK, 0); break;
                case 'Q': PostMessage(hwnd, WM_COMMAND, IDM_EXIT, 0); break;
                case 'C': PostMessage(hwnd, WM_COMMAND, IDM_COPY_TEXT, 0); break;
                case 'V': PostMessage(hwnd, WM_COMMAND, IDM_PASTE, 0); break;
                case 'R': PostMessage(hwnd, WM_COMMAND, IDM_POWER_CYCLE, 0); break;
                default: break;
                }
            } else if (wp == VK_OEM_COMMA) {
                PostMessage(hwnd, WM_COMMAND, IDM_SETTINGS, 0);
            }
            return 0;
        }
        if (msg == WM_SYSKEYDOWN) {
            /* the session's own actions never fire from a system key */
            if (osi_forward_key(g_session, msg, wp, lp)) return 0;
            break;
        }
        ks = osi_keysym_from_msg(wp, lp);
        if (!ks) break;
        /* The session's own actions first; then the console, through the
         * bindings like every other key. */
        sa = osisession_key_sysaction(g_session, ks);
        if (sa >= 0) {
            if (!repeat && !g_sysact_down[sa]) {
                g_sysact_down[sa] = 1;
                run_sysaction(sa);
                update_status();
            }
            return 0;
        }
        if (osi_forward_key(g_session, msg, wp, lp)) return 0;
        if (wp == VK_PAUSE && !repeat) { osisession_break(g_session); return 0; }
        break;
    }
    case WM_KEYUP: case WM_SYSKEYUP: {
        uint32_t ks;
        int sa;
        if (osi_controllers_map_key(msg, wp, lp)) return 0;
        ks = osi_keysym_from_msg(wp, lp);
        if (!ks) break;
        sa = osisession_key_sysaction(g_session, ks);
        if (sa >= 0) { g_sysact_down[sa] = 0; return 0; }
        /* A bound Alt's release stops here, so it does not also put the menu
         * bar into keyboard mode. */
        if (osi_forward_key(g_session, msg, wp, lp)) return 0;
        break;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            osisession_release_all(g_session);
            memset(g_sysact_down, 0, sizeof g_sysact_down);
        }
        return 0;

    case WM_TIMER:
        if (wp == IDT_STATUS) {
            update_status();
        } else if (wp == IDT_SYSACT) {
            int sa;
            while (osisession_sysaction_take(g_session, &sa)) {
                run_sysaction(sa);
                update_status();
            }
            poll_gamepads();
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDM_IMPORT_DISK:
            g_importing = 1;
            osi_import_disks(hwnd, g_session);
            g_importing = 0;
            return 0;
        case IDM_OPEN_SD: osi_open_sd_folder(hwnd, g_session); return 0;
        case IDM_TAPE_PLAY: tape_play(); return 0;
        case IDM_TAPE_RECORD: osisession_tape_record(g_session); update_status(); return 0;
        case IDM_TAPE_STOP: osisession_tape_stop(g_session); update_status(); return 0;
        case IDM_TAPE_SAVE: tape_save(); return 0;
        case IDM_COPY_TEXT: copy_screen_text(); return 0;
        case IDM_PASTE: paste_clipboard(); update_status(); return 0;
        case IDM_PASTE_CANCEL: osisession_paste_cancel(g_session); update_status(); return 0;
        case IDM_BREAK: osisession_break(g_session); update_status(); return 0;
        case IDM_POWER_CYCLE: run_sysaction(OSI_SYSACT_POWER_CYCLE); return 0;
        case IDM_FUJINET_RESTART: restart_session(); return 0;
        case IDM_PAUSE: osisession_set_paused(g_session, !osisession_is_paused(g_session)); return 0;
        case IDM_SHIFT_LOCK: toggle_shift_lock(); update_status(); return 0;
        case IDM_KEYS_TYPING:
            osisession_set_key_mode(g_session, OSI_KEYMODE_TYPING);
            update_status();
            return 0;
        case IDM_KEYS_POSITION:
            osisession_set_key_mode(g_session, OSI_KEYMODE_POSITIONAL);
            update_status();
            return 0;
        case IDM_CONTROLLERS: osi_controllers_window_toggle(hwnd, g_session); return 0;
        case IDM_DEBUGGER: osi_debugger_toggle(hwnd, g_session); return 0;
        case IDM_FULLSCREEN: toggle_fullscreen(hwnd); return 0;
        case IDM_SETTINGS: show_prefs(); return 0;
        case IDM_FUJINET_LOG: show_log(); return 0;
        case IDM_FUJINET_CONFIG: open_web_ui(hwnd); return 0;
        case IDM_HELP: osi_help_for(hwnd); return 0;
        case IDM_ABOUT: show_about(); return 0;
        case IDM_EXIT: PostMessage(hwnd, WM_CLOSE, 0, 0); return 0;
        default: break;
        }
        break;

    case WM_HELP:
        /* the Help button of the import chooser's message boxes (F1 is the console's) */
        if (g_importing) { osi_help_show(hwnd, "import-sd"); return TRUE; }
        break;

    case WM_DROPFILES: {
        const UINT n = DragQueryFileA((HDROP)wp, 0xFFFFFFFFu, NULL, 0);
        static char names[32][MAX_PATH];
        const char *list[32];
        UINT i, count = 0;
        for (i = 0; i < n && count < 32; i++)
            if (DragQueryFileA((HDROP)wp, i, names[count], MAX_PATH)) { list[count] = names[count]; count++; }
        DragFinish((HDROP)wp);
        if (count) load_media(list, (int)count);
        return 0;
    }

    /* a second launch hands its file to this one */
    case WM_COPYDATA: {
        const COPYDATASTRUCT *cd = (const COPYDATASTRUCT *)lp;
        if (cd && cd->dwData == 1 && cd->lpData && cd->cbData > 1 && cd->cbData < MAX_PATH) {
            char path[MAX_PATH];
            memcpy(path, cd->lpData, cd->cbData);
            path[sizeof path - 1] = '\0';
            const char *one[1];
            one[0] = path;
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            load_media(one, 1);
        }
        return TRUE;
    }

    case WM_CLOSE:
        osi_prefs_abandon();
        break;
    case WM_DESTROY:
        KillTimer(hwnd, IDT_STATUS);
        KillTimer(hwnd, IDT_SYSACT);
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

/* The path on the command line, quotes and all. */
static int command_line_path(const char *cmdline, char *out, size_t outsz)
{
    const char *p = cmdline;
    size_t n;
    if (!cmdline || !*cmdline) return 0;
    if (*p == '"') p++;
    snprintf(out, outsz, "%s", p);
    n = strlen(out);
    while (n && (out[n - 1] == '"' || out[n - 1] == ' ')) out[--n] = '\0';
    return out[0] != '\0';
}

/* One copy of the app: a second launch brings the first forward and hands it
 * the file it was started with. 1 when this process should exit. */
static int hand_over_to_running_instance(const char *path)
{
    HANDLE mutex = CreateMutexA(NULL, FALSE, INSTANCE_MUTEX);
    HWND other;
    if (!mutex || GetLastError() != ERROR_ALREADY_EXISTS)
        return 0;
    other = FindWindowA(WIN_CLASS, NULL);
    if (!other)
        return 0;
    if (path && path[0]) {
        COPYDATASTRUCT cd;
        cd.dwData = 1;
        cd.cbData = (DWORD)strlen(path) + 1;
        cd.lpData = (void *)path;
        SendMessageA(other, WM_COPYDATA, (WPARAM)g_hwnd, (LPARAM)&cd);
    }
    if (IsIconic(other)) ShowWindow(other, SW_RESTORE);
    SetForegroundWindow(other);
    return 1;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    WNDCLASSEX wc;
    MSG msg;
    osisession_start_opts opts;
    RECT want;
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_BAR_CLASSES | ICC_TAB_CLASSES | ICC_STANDARD_CLASSES };
    char media[MAX_PATH];
    int have_media, dpi;
    (void)prev;

    have_media = command_line_path(cmdline, media, sizeof media);
    if (hand_over_to_running_instance(have_media ? media : NULL))
        return 0;

    InitCommonControlsEx(&icc);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);     /* the folder browser */

    g_session = osisession_new(NULL);
    if (!g_session) {
        MessageBoxA(NULL, "Could not create the session (unusable config or data directories?)",
                    APP_TITLE, MB_ICONERROR | MB_OK);
        return 1;
    }
    g_accent_brush = CreateSolidBrush(RGB((OSISESSION_ACCENT_RGB >> 16) & 0xff,
                                          (OSISESSION_ACCENT_RGB >> 8) & 0xff,
                                          OSISESSION_ACCENT_RGB & 0xff));

    /* "aspect": 0 (the default) the television's shape, 1 square dots --
     * the family's meaning, shared with the other frontends */
    g_aspect = osisession_get_int(g_session, "aspect", 0) == 0;
    g_area = osisession_get_int(g_session, "display_area", 0);
    g_smooth = osisession_get_int(g_session, "smooth", 0);

    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = WIN_CLASS;
    wc.hIcon = LoadIcon(inst, MAKEINTRESOURCE(IDI_APPICON));
    wc.hIconSm = wc.hIcon;
    RegisterClassEx(&wc);

    /* The picture's size for the display area, plus chrome, at the screen's DPI. */
    dpi = osi_system_dpi();
    {
        int cw, ch;
        picture_size(dpi, &cw, &ch);
        SetRect(&want, 0, 0, cw, ch);
    }
    AdjustWindowRectEx(&want, WS_OVERLAPPEDWINDOW, TRUE, WS_EX_ACCEPTFILES);
    g_hwnd = CreateWindowEx(WS_EX_ACCEPTFILES, WIN_CLASS, APP_TITLE, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                            CW_USEDEFAULT, CW_USEDEFAULT, want.right - want.left,
                            want.bottom - want.top + osi_scale(24, dpi), NULL, NULL, inst, NULL);
    if (!g_hwnd) return 1;
    build_menu(g_hwnd);
    g_statusbar = CreateWindowExA(0, STATUSCLASSNAMEA, "", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                                  0, 0, 0, 0, g_hwnd, (HMENU)(INT_PTR)IDC_STATUSBAR, inst, NULL);
    layout_status_parts();
    osi_help_set_context(g_hwnd, "main", 1);
    g_display = osi_display_create(g_hwnd, g_session);
    osi_display_set_options(g_aspect, g_smooth);
    layout_children();
    ShowWindow(g_hwnd, show);

    osisession_default_opts(g_session, &opts);
    if (osisession_start(g_session, &opts) != 0)
        osi_message(g_hwnd, osisession_last_error(g_session), APP_TITLE, MB_ICONWARNING | MB_OK);
    if (have_media) {
        const char *one[1];
        one[0] = media;
        load_media(one, 1);
    }
    g_pad_generation = osisession_gamepad_generation(g_session);
    SetTimer(g_hwnd, IDT_STATUS, 250, NULL);
    SetTimer(g_hwnd, IDT_SYSACT, 100, NULL);
    update_status();

    if (env_on("OSI_OPEN_CONTROLLERS")) osi_controllers_window_toggle(g_hwnd, g_session);
    if (env_on("OSI_OPEN_DEBUGGER")) osi_debugger_show(g_hwnd, g_session);
    if (env_on("OSI_OPEN_SETTINGS")) show_prefs();

    while (GetMessage(&msg, NULL, 0, 0) > 0) {
        /* Before TranslateMessage, so the sub-windows' keys reach them
         * regardless of which child control has the focus. */
        if (osi_prefs_pretranslate(&msg)) continue;     /* first: it may be capturing a key */
        if (osi_help_pretranslate(&msg)) continue;
        if (osi_debugger_pretranslate(&msg)) continue;
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    osi_display_destroy();
    osisession_stop(g_session);
    osisession_free(g_session);
    DeleteObject(g_accent_brush);
    CoUninitialize();
    return (int)msg.wParam;
}
