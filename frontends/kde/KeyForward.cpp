/*
 * KeyForward -- see KeyForward.h.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KeyForward.h"

#include "osisession.h"

bool osiIsAppKey(const QKeyEvent *e)
{
    const int k = e->key();
    return k == Qt::Key_F9 || k == Qt::Key_F11 || k == Qt::Key_F12;
}

uint32_t osiKeysymFromQt(const QKeyEvent *e)
{
    /* On X11 and Wayland Qt reports the X keycode, which is the evdev code
     * plus 8. */
    const quint32 sc = e->nativeScanCode();
    if (sc >= 8) {
        const uint32_t ks = osisession_keysym_from_evdev(sc - 8);
        if (ks) return ks;
    }

    switch (e->key()) {
    case Qt::Key_Up:      return OSI_KEYSYM_UP;
    case Qt::Key_Down:    return OSI_KEYSYM_DOWN;
    case Qt::Key_Left:    return OSI_KEYSYM_LEFT;
    case Qt::Key_Right:   return OSI_KEYSYM_RIGHT;
    case Qt::Key_Tab:     return OSI_KEYSYM_TAB;
    case Qt::Key_Escape:  return OSI_KEYSYM_ESCAPE;
    case Qt::Key_Return:  return OSI_KEYSYM_RETURN;
    case Qt::Key_Enter:   return OSI_KEYSYM_KP_ENTER;
    case Qt::Key_Backspace: return OSI_KEYSYM_BACKSPACE;
    case Qt::Key_Space:   return OSI_KEYSYM_SPACE;
    case Qt::Key_Shift:   return OSI_KEYSYM_LSHIFT;
    case Qt::Key_Control: return OSI_KEYSYM_LCTRL;
    case Qt::Key_Alt:     return OSI_KEYSYM_LALT;
    default: break;
    }
    const int k = e->key();
    if (k >= Qt::Key_F1 && k <= Qt::Key_F12)
        return OSI_KEYSYM_F1 + (k - Qt::Key_F1);
    if (k >= Qt::Key_0 && k <= Qt::Key_9)
        return (uint32_t)('0' + (k - Qt::Key_0));
    if (k >= Qt::Key_A && k <= Qt::Key_Z)
        return (uint32_t)('a' + (k - Qt::Key_A));
    if (k >= 0x20 && k <= 0x7e)
        return (uint32_t)k;
    return 0;
}

bool osiForwardKey(osisession *session, const QKeyEvent *e, uint32_t keysym, bool down)
{
    unsigned mods = 0;
    const Qt::KeyboardModifiers qm = e->modifiers();
    if (qm & Qt::ShiftModifier) mods |= OSI_MOD_SHIFT;
    if (qm & Qt::ControlModifier) mods |= OSI_MOD_CTRL;
    if (qm & Qt::AltModifier) mods |= OSI_MOD_ALT;
    if (qm & Qt::MetaModifier) mods |= OSI_MOD_META;
    uint32_t uni = 0;
    const QString text = e->text();
    if (!text.isEmpty()) {
        const char32_t ch = text.toUcs4().value(0);
        if (ch >= 0x20 && ch != 0x7f) uni = ch;
    }
    return osisession_key_event(session, keysym, uni, down ? 1 : 0, mods, e->isAutoRepeat() ? 1 : 0) != 0;
}
