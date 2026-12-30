/*
 * ChipTabs -- see ChipTabs.h.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ChipTabs.h"

#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QVBoxLayout>
#include <cstring>

#include "../FujiNetWindows.h"
#include "DebugUi.h"

using dbgui::hx;
using dbgui::yesNo;

namespace {

/* The memory map as the machine sees it now, a line a region. */
QString memoryMap(osidebug *d)
{
    static osidebug_region map[64];
    const int n = osidebug_memory_map(d, map, 64);
    QString s = QStringLiteral("\nMemory map\n");
    for (int i = 0; i < n; ++i)
        s += QStringLiteral("  $%1-$%2  %3%4  %5\n").arg(hx(map[i].low, 4), hx(map[i].high, 4),
                 map[i].readable ? QStringLiteral("r") : QStringLiteral("-"),
                 map[i].writable ? QStringLiteral("w") : QStringLiteral("-"), QString::fromUtf8(map[i].name));
    return s;
}

const char *const kLinkStates[] = { "idle", "waiting for a reply", "orphaned" };

} // namespace

/* ---- the keyboard matrix ------------------------------------------------------------- */

/* The 8 x 8 matrix as the 600 board scans it: a held key lit in the accent,
 * the rows the CPU selects (a 0 in $DF00's bit) marked. */
class KeyMatrixWidget : public QWidget {
public:
    KeyMatrixWidget() { setFixedSize(kHead + OSI_KEY_COLS * kW + 2, kTitleH + OSI_KEY_ROWS * kH + 2); }
    void set(const uint8_t matrix[8], uint8_t select)
    {
        if (!memcmp(matrix, m_matrix, 8) && select == m_select) return;
        memcpy(m_matrix, matrix, 8);
        m_select = select;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        QFont f = font();
        f.setPointSizeF(qMax(7.0, f.pointSizeF() * 0.8));
        p.setFont(f);
        p.setPen(palette().color(QPalette::Text));
        for (int c = 0; c < OSI_KEY_COLS; ++c)
            p.drawText(QRect(kHead + c * kW, 0, kW, kTitleH), Qt::AlignCenter, QStringLiteral("col %1").arg(c));
        for (int r = 0; r < OSI_KEY_ROWS; ++r) {
            const bool sel = !((m_select >> r) & 1);
            p.setPen(palette().color(QPalette::Text));
            p.drawText(QRect(0, kTitleH + r * kH, kHead - 2, kH - 2), Qt::AlignRight | Qt::AlignVCenter,
                       QStringLiteral("%1row %2").arg(sel ? QStringLiteral("► ") : QString()).arg(r));
            for (int c = 0; c < OSI_KEY_COLS; ++c) {
                const QRect cell(kHead + c * kW, kTitleH + r * kH, kW - 3, kH - 2);
                const char *name = osi_key_name(r, c);
                const bool on = (m_matrix[r] >> c) & 1u;
                p.setPen(palette().color(QPalette::Mid));
                p.setBrush(on ? osiAccentColor() : (name ? palette().color(QPalette::Base) : palette().color(QPalette::Window)));
                p.drawRoundedRect(cell, 3, 3);
                if (!name) continue;
                p.setPen(on ? osiAccentInk() : palette().color(QPalette::Text));
                p.drawText(cell, Qt::AlignCenter, QString::fromUtf8(name));
            }
        }
    }

private:
    static constexpr int kW = 88, kH = 22, kTitleH = 18, kHead = 76;
    uint8_t m_matrix[8] = {};
    uint8_t m_select = 0xFF;
};

/* The DAC's level now, with a mark while the 630's tone sounds. */
class LevelMeter : public QWidget {
public:
    LevelMeter() { setFixedSize(300, 16); }
    void set(int level, bool tone)
    {
        if (level == m_level && tone == m_tone) return;
        m_level = level;
        m_tone = tone;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setPen(palette().color(QPalette::Mid));
        p.setBrush(palette().color(QPalette::Base));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
        p.setPen(Qt::NoPen);
        p.setBrush(m_tone ? osiAccentColor() : osiAccentTextColor(this));
        p.drawRect(1, 1, qBound(0, (width() - 2) * m_level / 255, width() - 2), height() - 2);
    }

private:
    int m_level = -1;
    bool m_tone = false;
};

/* ---- Sound ----------------------------------------------------------------------------- */

SoundTab::SoundTab(osidebug *debugger, QWidget *parent) : QWidget(parent), m_dbg(debugger)
{
    auto *v = new QVBoxLayout(this);
    m_sound = new QLabel;
    m_sound->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(m_sound);
    m_meter = new LevelMeter;
    v->addWidget(m_meter, 0, Qt::AlignLeft);
    v->addWidget(dbgui::dimLabel(QStringLiteral("The DAC's value ($DF00's last write, 8 bits on a Series II with $D800 "
                                                "bit 4 set; 4 bits on a Series I); in the accent while the 630's "
                                                "tone sounds. The tone is 49152 / the divisor at $F7C0, switched by "
                                                "$F7E0 bit 1.")));
    auto *head = new QHBoxLayout;
    head->addWidget(dbgui::titleLabel(QStringLiteral("Sound writes: $DF00, $D800, $F7C0, $F7E0")), 1);
    auto *clear = new QPushButton(QStringLiteral("Clear"));
    connect(clear, &QPushButton::clicked, this, [this] {
        osidebug_io_events_clear(m_dbg);
        refresh();
    });
    head->addWidget(clear);
    v->addLayout(head);
    m_writes = dbgui::monoView();
    v->addWidget(m_writes, 1);
}

void SoundTab::refresh()
{
    osidebug_io io = {};
    osidebug_io_get(m_dbg, &io);
    m_sound->setText(QStringLiteral("DAC %1, value $%2 (%3).   630 tone %4, divisor $%5, %6 Hz, $F7E0 = $%7.\n%8 samples "
                                    "since power-on.")
                         .arg(io.dac_on ? QStringLiteral("on") : QStringLiteral("off"), hx(io.dac_value, 2))
                         .arg(io.dac_value).arg(io.tone_on ? QStringLiteral("on") : QStringLiteral("off"),
                                                hx(io.tone_div, 2)).arg(io.tone_hz).arg(hx(io.ctl630, 2))
                         .arg((qulonglong)io.audio_samples));
    m_meter->set(io.dac_value, io.tone_on != 0);
    static osidebug_io_event ev[300];
    const int ne = osidebug_io_events(m_dbg, ev, 300);
    QString text;
    for (int i = 0; i < ne; ++i) {
        const uint16_t a = ev[i].addr;
        if (a != 0xDF00 && a != 0xD800 && a != 0xF7C0 && a != 0xF7E0) continue;
        if (!ev[i].is_write) continue;
        text += QStringLiteral("frame %1  PC $%2  $%3 <- $%4\n").arg(ev[i].frame, 5).arg(hx(ev[i].pc, 4), hx(a, 4),
                    hx(ev[i].value, 2));
    }
    if (text.isEmpty()) text = QStringLiteral("(no sound writes since the debugger attached)\n");
    dbgui::setText(m_writes, text, dbgui::atEnd(m_writes));
}

/* ---- Card & I/O ------------------------------------------------------------------------- */

CardIoTab::CardIoTab(osidebug *debugger, QWidget *parent) : QWidget(parent), m_dbg(debugger)
{
    auto *root = new QVBoxLayout(this);

    /* the matrix and the registers on top, in a box that scrolls sideways
     * rather than widen the window */
    auto *top = new QWidget;
    auto *th = new QHBoxLayout(top);
    auto *keys = new QGroupBox(QStringLiteral("Keyboard matrix ($DF00)"));
    auto *kv = new QVBoxLayout(keys);
    m_matrix = new KeyMatrixWidget;
    kv->addWidget(m_matrix);
    kv->addWidget(dbgui::dimLabel(QStringLiteral("Lit: held. A row is selected by a 0 in its bit of $DF00 (►); a held "
                                                 "key reads as a 0 in its column. Row 7 and row 4 carry the "
                                                 "joysticks.")));
    th->addWidget(keys);

    auto *regs = new QGroupBox(QStringLiteral("Registers"));
    auto *rv = new QVBoxLayout(regs);
    m_regs = new QLabel;
    m_regs->setFont(dbgui::monoFont(m_regs->font()));
    m_regs->setTextInteractionFlags(Qt::TextSelectableByMouse);
    rv->addWidget(m_regs);
    rv->addStretch(1);
    th->addWidget(regs);
    th->addStretch(1);
    auto *topScroll = new QScrollArea;
    topScroll->setWidget(top);
    topScroll->setWidgetResizable(true);
    topScroll->setFrameShape(QFrame::NoFrame);
    topScroll->setFixedHeight(top->sizeHint().height() + topScroll->horizontalScrollBar()->sizeHint().height() + 4);
    root->addWidget(topScroll);

    /* the card and the memory map, the I/O log */
    auto *split = new QSplitter(Qt::Horizontal);
    m_text = dbgui::monoView();
    split->addWidget(m_text);

    auto *logBox = new QWidget;
    auto *lv = new QVBoxLayout(logBox);
    lv->setContentsMargins(0, 0, 0, 0);
    auto *head = new QHBoxLayout;
    head->addWidget(dbgui::titleLabel(QStringLiteral("I/O log: every register access")), 1);
    auto *clear = new QPushButton(QStringLiteral("Clear"));
    connect(clear, &QPushButton::clicked, this, [this] {
        osidebug_io_events_clear(m_dbg);
        refresh();
    });
    head->addWidget(clear);
    lv->addLayout(head);
    m_log = dbgui::monoView();
    lv->addWidget(m_log, 1);
    split->addWidget(logBox);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    split->setChildrenCollapsible(false);
    root->addWidget(split, 1);
}

void CardIoTab::refresh()
{
    refreshIo();
    refreshCard();
}

void CardIoTab::refreshIo()
{
    osidebug_io io = {};
    osidebug_video v = {};
    osidebug_io_get(m_dbg, &io);
    osidebug_video_get(m_dbg, &v);

    m_matrix->set(io.matrix, io.row_select);

    QString p;
    p += QStringLiteral("$DF00 row select  $%1  reads $%2\n").arg(hx(io.row_select, 2), hx(io.reads_as, 2));
    p += QStringLiteral("SHIFT LOCK       %1\n").arg(io.shift_lock ? QStringLiteral("latched") : QStringLiteral("off"));
    p += QStringLiteral("BREAK            %1\n").arg(io.break_held ? QStringLiteral("held") : QStringLiteral("up"));
    p += QStringLiteral("$D800 control    $%1  %2 x %3%4%5\n").arg(hx(v.d800, 2)).arg(v.cols).arg(v.rows)
             .arg(v.color_on ? QStringLiteral(", colour") : QString(),
                  v.dac_on ? QStringLiteral(", DAC on") : QString());
    p += QStringLiteral("Cassette ACIA $F000  CR $%1  SR $%2  RDR $%3  TDR $%4  %5 baud\n")
             .arg(hx(io.acia_cr, 2), hx(io.acia_sr, 2), hx(io.acia_rdr, 2), hx(io.acia_tdr, 2)).arg(io.baud);
    if (io.tape_playing)
        p += QStringLiteral("Tape            playing %1 / %2\n").arg(io.tape_pos).arg(io.tape_len);
    else if (io.tape_recording)
        p += QStringLiteral("Tape            recording, %1 bytes\n").arg(io.tape_recorded);
    else
        p += QStringLiteral("Tape            stopped%1\n")
                 .arg(io.tape_recorded ? QStringLiteral(", %1 bytes recorded").arg(io.tape_recorded) : QString());
    m_regs->setText(p.trimmed());

    static osidebug_io_event ioe[300];
    const int n = osidebug_io_events(m_dbg, ioe, 300);
    QString t;
    for (int i = 0; i < n; ++i)
        t += QStringLiteral("frame %1  PC $%2  %3 $%4 %5 $%6\n").arg(ioe[i].frame, 5).arg(hx(ioe[i].pc, 4),
                 ioe[i].is_write ? QStringLiteral("WR") : QStringLiteral("RD"), hx(ioe[i].addr, 4),
                 ioe[i].is_write ? QStringLiteral("<-") : QStringLiteral("->"), hx(ioe[i].value, 2));
    if (!n) t = QStringLiteral("(no register accesses since the debugger attached)\n");
    dbgui::setText(m_log, t, dbgui::atEnd(m_log));
}

void CardIoTab::refreshCard()
{
    osidebug_card c = {};
    char info[256] = "";
    osidebug_card_get(m_dbg, &c);
    osidebug_card_info(m_dbg, info, sizeof info);
    QString t = QString::fromUtf8(info) + QStringLiteral("\n\n");
    if (!c.present) {
        dbgui::setText(m_text, t + QStringLiteral("(no FujiNet card)\n") + memoryMap(m_dbg));
        return;
    }
    t += QStringLiteral("Link           %1\n").arg(c.link_up ? "up" : "down");
    t += QStringLiteral("RAM blocks     enabled $%1 (bits 0-2 the blocks, bit 3 the floppy)\n").arg(hx(c.enabled, 2));
    t += QStringLiteral("NVRAM          $%1   DIP switches forced off $%2   CONFIG prefs $%3\n")
             .arg(hx(c.saved, 2), hx(c.forced_off, 2), hx(c.prefs, 2));
    t += QStringLiteral("\nFloppy PIA $C000   ORA $%1  DDRA $%2  CRA $%3  ORB $%4  DDRB $%5  CRB $%6  in A $%7\n")
             .arg(hx(c.pia_ora, 2), hx(c.pia_ddra, 2), hx(c.pia_cra, 2), hx(c.pia_orb, 2), hx(c.pia_ddrb, 2),
                  hx(c.pia_crb, 2), hx(c.pia_in_a, 2));
    t += QStringLiteral("Floppy ACIA $C010  CR $%1  SR $%2  RDR $%3\n").arg(hx(c.acia_cr, 2), hx(c.acia_sr, 2), hx(c.acia_rdr, 2));
    t += QStringLiteral("Drive          %1   head loaded %2   write gate %3\n")
             .arg(QString(QChar('A' + c.drive)), yesNo(c.head_loaded), yesNo(c.writing));
    t += QStringLiteral("Tracks         A %1   B %2   C %3   D %4   track buffered %5\n")
             .arg(c.track[0]).arg(c.track[1]).arg(c.track[2]).arg(c.track[3]).arg(yesNo(c.track_loaded));
    t += QStringLiteral("Disks          present $%1   write-protected $%2\n").arg(hx(c.present_mask, 2), hx(c.wprot_mask, 2));
    t += QStringLiteral("Index          %1   %2 us into the revolution   slot %3\n")
             .arg(c.index ? QStringLiteral("hole under the sensor") : QStringLiteral("no hole")).arg(c.rev_pos_us)
             .arg(c.slot >= 0 ? QString::number(c.slot) : QStringLiteral("in the hole"));
    t += QStringLiteral("\nPipe $C200     STATUS $%1  %2 bytes waiting  %3 queued by PUTC  TICK $%4\n")
             .arg(hx(c.pipe_status, 2)).arg(c.pipe_avail).arg(c.pipe_tx).arg(hx(c.tick, 2));
    t += QStringLiteral("Link state     %1\n").arg(QString::fromLatin1(c.link_state >= 0 && c.link_state < 3 ? kLinkStates[c.link_state] : "?"));
    dbgui::setText(m_text, t + memoryMap(m_dbg));
}
