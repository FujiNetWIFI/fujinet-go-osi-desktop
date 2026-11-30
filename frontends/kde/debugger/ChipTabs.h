/*
 * The debugger's chip tabs: Sound (the DAC, the 630's tone and the sound
 * writes) and Card & I/O (the keyboard's 8 x 8 matrix with the row select, the
 * $D800 control register, the cassette ACIA, the FujiNet card's RAM blocks,
 * NVRAM and DIP switches, the floppy's PIA/ACIA, drives and index, the pipe,
 * the memory map and the I/O event log).
 *
 * Each is refreshed by the debugger window while it shows.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QWidget>

#include "osidebug.h"

class KeyMatrixWidget;
class LevelMeter;
class QLabel;
class QPlainTextEdit;

class SoundTab : public QWidget {
public:
    explicit SoundTab(osidebug *debugger, QWidget *parent = nullptr);
    void refresh();

private:
    osidebug *m_dbg;
    QLabel *m_sound = nullptr;
    LevelMeter *m_meter = nullptr;
    QPlainTextEdit *m_writes = nullptr;
};

class CardIoTab : public QWidget {
public:
    explicit CardIoTab(osidebug *debugger, QWidget *parent = nullptr);
    void refresh();

private:
    void refreshIo();
    void refreshCard();

    osidebug *m_dbg;
    KeyMatrixWidget *m_matrix = nullptr;
    QLabel *m_regs = nullptr;
    QPlainTextEdit *m_text = nullptr;
    QPlainTextEdit *m_log = nullptr;
};
