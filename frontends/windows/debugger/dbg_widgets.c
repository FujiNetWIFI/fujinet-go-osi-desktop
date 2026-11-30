/*
 * The debugger window's keyboard-matrix widget (Win32). See dbg_widgets.h.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "dbg_widgets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osisession.h"
#include "../win_common.h"

#define ON_ACCENT RGB(0x14, 0x14, 0x14)      /* dark text on the accent */
#define ACCENT_COLORREF RGB((OSISESSION_ACCENT_RGB >> 16) & 255, (OSISESSION_ACCENT_RGB >> 8) & 255, OSISESSION_ACCENT_RGB & 255)
#define ACCENT_DARK_COLORREF RGB((OSISESSION_ACCENT_DARK_RGB >> 16) & 255, (OSISESSION_ACCENT_DARK_RGB >> 8) & 255, OSISESSION_ACCENT_DARK_RGB & 255)
#define LABEL_W 22

typedef struct {
    osidebug_io io;
    HFONT mono;
    int mono_w, mono_h, dpi;
} wstate;

#define S(w, v) osi_scale((v), (w)->dpi)

static int cell_w(int mono_w, int dpi) { return mono_w * 9 + osi_scale(8, dpi); }
static int cell_h(int mono_h, int dpi) { return mono_h + osi_scale(6, dpi); }

void dbg_matrix_size(int mono_w, int mono_h, int dpi, int *w, int *h)
{
    *w = osi_scale(LABEL_W, dpi) + 8 * cell_w(mono_w, dpi) + 1;
    *h = mono_h + osi_scale(4, dpi) + 8 * cell_h(mono_h, dpi) + 1;
}

static void fill_rgb(HDC dc, const RECT *r, COLORREF colour)
{
    HBRUSH b = CreateSolidBrush(colour);
    FillRect(dc, r, b);
    DeleteObject(b);
}

static void frame_rgb(HDC dc, const RECT *r, COLORREF colour, int w)
{
    HBRUSH b = CreateSolidBrush(colour);
    RECT t = *r;
    int i;
    for (i = 0; i < w; i++) {
        FrameRect(dc, &t, b);
        InflateRect(&t, -1, -1);
    }
    DeleteObject(b);
}

static void text_in(HDC dc, const char *text, RECT *r, UINT fmt)
{
    wchar_t w[64];
    MultiByteToWideChar(CP_UTF8, 0, text, -1, w, 64);
    DrawTextW(dc, w, -1, r, fmt | DT_NOPREFIX);
}

static void paint_matrix(wstate *w, HDC dc, const RECT *c)
{
    const int cw = cell_w(w->mono_w, w->dpi), ch = cell_h(w->mono_h, w->dpi);
    const int x0 = S(w, LABEL_W), y0 = w->mono_h + S(w, 4);
    int row, col;
    FillRect(dc, c, GetSysColorBrush(COLOR_WINDOW));
    SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
    for (col = 0; col < OSI_KEY_COLS; col++) {
        char t[8];
        RECT r;
        snprintf(t, sizeof t, "c%d", col);
        SetRect(&r, x0 + col * cw, 0, x0 + (col + 1) * cw, w->mono_h);
        text_in(dc, t, &r, DT_CENTER | DT_SINGLELINE);
    }
    for (row = 0; row < OSI_KEY_ROWS; row++) {
        char t[8];
        RECT r;
        const int selected = ((w->io.row_select >> row) & 1) == 0;
        snprintf(t, sizeof t, "r%d", row);
        SetRect(&r, 0, y0 + row * ch, x0 - S(w, 2), y0 + (row + 1) * ch);
        SetTextColor(dc, selected ? GetSysColor(COLOR_WINDOWTEXT) : GetSysColor(COLOR_GRAYTEXT));
        text_in(dc, t, &r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        for (col = 0; col < OSI_KEY_COLS; col++) {
            const char *name = osi_key_name(row, col);
            const int held = (w->io.matrix[row] >> col) & 1;
            RECT cell;
            SetRect(&cell, x0 + col * cw, y0 + row * ch, x0 + (col + 1) * cw, y0 + (row + 1) * ch);
            if (held) fill_rgb(dc, &cell, ACCENT_COLORREF);
            else if (!name) fill_rgb(dc, &cell, RGB(0xf0, 0xf0, 0xf0));
            InflateRect(&cell, -1, -1);
            frame_rgb(dc, &cell, held ? ACCENT_DARK_COLORREF : RGB(0xd0, 0xd0, 0xd8), 1);
            if (name) {
                RECT t = cell;
                SetTextColor(dc, held ? ON_ACCENT : GetSysColor(COLOR_WINDOWTEXT));
                text_in(dc, name, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
        }
        if (selected) {
            RECT line;
            SetRect(&line, x0, y0 + row * ch, x0 + OSI_KEY_COLS * cw, y0 + (row + 1) * ch);
            frame_rgb(dc, &line, RGB(0x1a, 0x1a, 0x1a), 2);
        }
    }
}

static LRESULT CALLBACK matrix_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    wstate *w = (wstate *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)calloc(1, sizeof(wstate)));
        break;
    case WM_NCDESTROY:
        free(w);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    case WM_PAINT:
        if (w) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps), mem;
            RECT c;
            HBITMAP bmp;
            HGDIOBJ oldbmp, oldfont = NULL;
            GetClientRect(hwnd, &c);
            mem = CreateCompatibleDC(dc);
            bmp = CreateCompatibleBitmap(dc, c.right > 0 ? c.right : 1, c.bottom > 0 ? c.bottom : 1);
            oldbmp = SelectObject(mem, bmp);
            if (w->mono) oldfont = SelectObject(mem, w->mono);
            SetBkMode(mem, TRANSPARENT);
            paint_matrix(w, mem, &c);
            BitBlt(dc, 0, 0, c.right, c.bottom, mem, 0, 0, SRCCOPY);
            if (oldfont) SelectObject(mem, oldfont);
            SelectObject(mem, oldbmp);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void dbg_widgets_register(HINSTANCE inst)
{
    static int done;
    WNDCLASSW wc;
    if (done) return;
    done = 1;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = matrix_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = L"OsiDbgMatrix";
    RegisterClassW(&wc);
}

HWND dbg_matrix_create(HWND parent, int id)
{
    return CreateWindowExW(0, L"OsiDbgMatrix", L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)id,
                           (HINSTANCE)GetWindowLongPtrW(parent, GWLP_HINSTANCE), NULL);
}

void dbg_matrix_update(HWND matrix, const osidebug_io *io, HFONT mono, int mono_w, int mono_h, int dpi)
{
    wstate *w = (wstate *)GetWindowLongPtrW(matrix, GWLP_USERDATA);
    if (!w) return;
    w->io = *io;
    w->mono = mono;
    w->mono_w = mono_w;
    w->mono_h = mono_h;
    w->dpi = dpi > 0 ? dpi : 96;
    InvalidateRect(matrix, NULL, FALSE);
}
