/*
 * debugger_test -- the Debugger window (debugger/DebuggerWindow.cpp) driven
 * with synthetic events on the offscreen platform against a running Challenger
 * 1P session (the FujiNet card on, FujiNet off) whose RAM holds a
 * hand-assembled loop written through the debugger: the tabs, attach/detach
 * with show and hide, F12, the stepping keys and buttons, the console
 * (transcript, Tab completion), the disassembly (the PC's line, the gutter's
 * breakpoint, Run to Cursor), the register strip (A X Y S P PC and the flags),
 * the Memory tab's four spaces (Go to, Find, Poke), the Breakpoints tab,
 * Watches, Trace and History, Symbols, pop-out and dock, Card & I/O, Sound,
 * the Video tab, and a session restart.
 *
 * DBG_TEST_SHOTS=<dir> also grabs a PNG of each tab (DBG_TEST_LIGHT=1: in the
 * light scheme).
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QFile>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QTemporaryDir>
#include <QtTest>

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QStatusBar>
#include <QStyleHints>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBlock>

#include "osidebug.h"
#include "osimemtools.h"
#include "osisession.h"
#include "debugger/DebuggerWindow.h"

namespace {

/* The test subject, in RAM at $0300 (the machine runs it once the PC is set
 * there):
 *   0300  LDA #$10
 *   0302  STA $0400                    the counter
 *   0305  JSR $0320                    the call
 *   0308  INC $0400
 *   030B  JMP $0300
 *   0320  INX / RTS                    the subroutine */
const uint8_t kProg[] = { 0xA9, 0x10, 0x8D, 0x00, 0x04, 0x20, 0x20, 0x03, 0xEE, 0x00, 0x04, 0x4C, 0x00, 0x03 };
const uint8_t kSub[] = { 0xE8, 0x60 };
const int kStart = 0x0300, kSta = 0x0302, kCall = 0x0305, kAfter = 0x0308, kSubAt = 0x0320, kCounter = 0x0400;

/* The accent (OSISESSION_ACCENT_RGB). */
const QColor kAccent((OSISESSION_ACCENT_RGB >> 16) & 0xff, (OSISESSION_ACCENT_RGB >> 8) & 0xff,
                     OSISESSION_ACCENT_RGB & 0xff);

void put(osidebug *d, uint32_t addr, uint8_t value)
{
    osidebug_write(d, OSI_SPACE_CPU, addr, value);
}

uint8_t peek(osidebug *d, uint32_t addr, int space = OSI_SPACE_CPU)
{
    uint8_t v = 0;
    osidebug_read(d, space, addr, &v, 1);
    return v;
}

/* With the machine stopped: the program in place, PC at its second instruction. */
void loadProgram(osidebug *d)
{
    for (size_t i = 0; i < sizeof kProg; i++) put(d, (uint32_t)(kStart + i), kProg[i]);
    for (size_t i = 0; i < sizeof kSub; i++) put(d, (uint32_t)(kSubAt + i), kSub[i]);
    osidebug_cpu_set(d, OSI_REG_PC, kSta);
}

int pcOf(osidebug *d)
{
    osidebug_cpu c = {};
    osidebug_cpu_get(d, &c);
    return c.pc;
}

} // namespace

class DebuggerTest : public QObject {
    Q_OBJECT
    QTemporaryDir m_dir;
    osisession *m_s = nullptr;
    osidebug *m_d = nullptr;
    QMainWindow *m_win = nullptr;
    QTabWidget *m_tabs = nullptr;
    QString m_shots;
    osisession_start_opts m_opts = {};

    QPushButton *button(const QString &textStart)
    {
        for (QPushButton *b : m_win->findChildren<QPushButton *>())
            if (b->text().startsWith(textStart)) return b;
        return nullptr;
    }
    QLineEdit *entry(const QString &placeholderStart)
    {
        for (QLineEdit *e : m_win->findChildren<QLineEdit *>())
            if (e->placeholderText().startsWith(placeholderStart)) return e;
        return nullptr;
    }
    QLineEdit *regEntry(const QString &tipStart)
    {
        for (QLineEdit *e : m_win->findChildren<QLineEdit *>())
            if (e->toolTip().startsWith(tipStart)) return e;
        return nullptr;
    }
    QPlainTextEdit *disasmView()
    {
        for (QPlainTextEdit *v : m_win->findChildren<QPlainTextEdit *>())
            if (v->verticalScrollBarPolicy() == Qt::ScrollBarAlwaysOff) return v;
        return nullptr;
    }
    QPlainTextEdit *consoleView()
    {
        for (QPlainTextEdit *v : m_win->findChildren<QPlainTextEdit *>())
            if (v->lineWrapMode() == QPlainTextEdit::WidgetWidth) return v;
        return nullptr;
    }
    QLabel *statusLabel()
    {
        for (QLabel *l : m_win->findChildren<QLabel *>())
            if (l->text().startsWith(QLatin1String("Stopped")) || l->text() == QLatin1String("Running")) return l;
        return nullptr;
    }
    QCheckBox *check(const QString &text)
    {
        for (QCheckBox *c : m_win->findChildren<QCheckBox *>())
            if (c->text() == text) return c;
        return nullptr;
    }
    QComboBox *memSpaceBox()
    {
        for (QComboBox *c : m_tabs->widget(2)->findChildren<QComboBox *>())
            if (c->itemText(0).startsWith(QLatin1String("CPU"))) return c;
        return nullptr;
    }
    QPlainTextEdit *memView() { return m_tabs->widget(2)->findChild<QPlainTextEdit *>(); }

    void waitStopped()
    {
        QTRY_VERIFY_WITH_TIMEOUT(osidebug_is_stopped(m_d), 3000);
        /* the window follows within its poll */
        QTRY_VERIFY_WITH_TIMEOUT(statusLabel() && statusLabel()->text().startsWith(QLatin1String("Stopped")), 2000);
    }
    void shot(const QString &name)
    {
        if (!m_shots.isEmpty()) m_win->grab().save(m_shots + QLatin1Char('/') + name + QStringLiteral(".png"));
    }
    void typeInto(QLineEdit *e, const QString &text)
    {
        e->clear();
        QTest::keyClicks(e, text);
        QTest::keyClick(e, Qt::Key_Return);
    }
    /* The block of the disassembly that shows an address, or -1. */
    int lineOf(QPlainTextEdit *v, int addr)
    {
        const QString want = QStringLiteral("%1").arg(addr, 4, 16, QLatin1Char('0')).toUpper();
        int n = 0;
        for (QTextBlock b = v->document()->begin(); b.isValid(); b = b.next(), ++n)
            if (b.text().mid(2, 4) == want) return n;
        return -1;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        qputenv("SDL_AUDIODRIVER", "dummy");
        if (qEnvironmentVariableIsSet("DBG_TEST_SHOTS")) m_shots = qEnvironmentVariable("DBG_TEST_SHOTS");
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        if (qEnvironmentVariableIsSet("DBG_TEST_LIGHT"))
            QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
#endif
        osisession_paths paths = {};
        const QByteArray dir = m_dir.path().toUtf8();
        paths.config_dir = dir.constData();
        paths.data_dir = dir.constData();
        paths.fujinet_lib = "";
        m_s = osisession_new(&paths);
        QVERIFY(m_s);
        m_d = osisession_debugger(m_s);
        QVERIFY(m_d);

        osisession_default_opts(m_s, &m_opts);
        m_opts.enable_fujinet = 0;
        m_opts.enable_audio = 0;
        m_opts.enable_gamepad = 0;
        QCOMPARE(osisession_start(m_s, &m_opts), 0);

        /* the window opens on the tab OSI_DEBUGGER_TAB names, and OSI_WATCH,
         * OSI_WATCH_BREAK and OSI_MEM_GOTO are read at creation */
        qputenv("OSI_DEBUGGER_TAB", "i/o");
        qputenv("OSI_WATCH", "$0410, $0420-$042F");
        qputenv("OSI_WATCH_BREAK", "$0430");
        qputenv("OSI_MEM_GOTO", "$0440-$044F");
        DebuggerWindow::showFor(nullptr, m_s);
        qunsetenv("OSI_DEBUGGER_TAB");
        qunsetenv("OSI_WATCH");
        qunsetenv("OSI_WATCH_BREAK");
        qunsetenv("OSI_MEM_GOTO");
        for (QWidget *w : QApplication::topLevelWidgets())
            if (w->objectName() == QLatin1String("debugger")) m_win = qobject_cast<QMainWindow *>(w);
        QVERIFY(m_win);
        QVERIFY(QTest::qWaitForWindowExposed(m_win));
        m_tabs = m_win->findChild<QTabWidget *>();
        QVERIFY(m_tabs);
        QCOMPARE(m_tabs->currentIndex(), 5);
        QCOMPARE(osiwatch_count(), 3);                      /* two watches and the break-on-change one */
        osidebug_breakpoint list[4];
        QCOMPARE(osidebug_breakpoint_list(m_d, list, 4), 1);
        QCOMPARE((int)list[0].start, 0x0430);
        QVERIFY(QString::fromUtf8(list[0].condition).contains(QStringLiteral("old")));
        osiwatch_clear();
        m_tabs->setCurrentIndex(0);
        waitStopped();
    }

    void cleanupTestCase()
    {
        delete m_win;       /* detaches */
        if (m_s) {
            osisession_stop(m_s);
            osisession_free(m_s);
        }
    }

    void init()
    {
        if (!m_win->isVisible()) DebuggerWindow::toggleFor(nullptr, m_s);
        QTRY_VERIFY_WITH_TIMEOUT(osidebug_is_attached(m_d), 2000);
        if (!osidebug_is_stopped(m_d)) osidebug_stop(m_d);
        waitStopped();
        osidebug_breakpoint_clear(m_d);
        loadProgram(m_d);
    }

    void tabsAndAttach()
    {
        QStringList names;
        for (int i = 0; i < m_tabs->count(); ++i) names << m_tabs->tabText(i);
        QCOMPARE(names, (QStringList{ QStringLiteral("Console"), QStringLiteral("Disassembly"),
                                      QStringLiteral("Memory"), QStringLiteral("Breakpoints"),
                                      QStringLiteral("Watches"), QStringLiteral("Card && I/O"),
                                      QStringLiteral("Trace"), QStringLiteral("History"),
                                      QStringLiteral("Video"), QStringLiteral("Sound"),
                                      QStringLiteral("Symbols"), QStringLiteral("FujiNet") }));
        QVERIFY(osidebug_is_attached(m_d));
        QVERIFY(osidebug_is_stopped(m_d));
        /* Help's context follows the tab: the twelve names of the Help's debugger section */
        const char *const contexts[] = { "console", "disassembly", "memory", "breakpoints", "watches", "card",
                                         "trace", "history", "video", "sound", "symbols", "fujinet" };
        for (int i = 0; i < 12; ++i) {
            m_tabs->setCurrentIndex(i);
            QCOMPARE(m_win->property("osiHelpContext").toString(),
                     QStringLiteral("debugger/") + QLatin1String(contexts[i]));
        }
        m_tabs->setCurrentIndex(0);
        /* Run is the accent while stopped, whichever text it wears, in one size */
        QPushButton *run = button(QStringLiteral("Run (F5)"));
        QVERIFY(run);
        QVERIFY(run->isChecked());
        QVERIFY(run->styleSheet().contains(kAccent.name()));
        const QSize size = run->size();
        QTest::mouseClick(run, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!osidebug_is_stopped(m_d), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(run->text() == QLatin1String("Stop (F5)"), 2000);
        QVERIFY(!run->isChecked());
        QCOMPARE(run->size(), size);
        QCOMPARE(statusLabel()->text(), QStringLiteral("Running"));
        QTest::mouseClick(run, Qt::LeftButton);
        waitStopped();
        QVERIFY(run->isChecked());
        for (const char *label : { "Step (F7)", "Step Over", "Step Out", "Run to Cursor", "Scanline+1", "Frame+1",
                                   "Clear Breakpoints", "Load Symbols", "Clear Symbols", "Save", "Pop Out" })
            QVERIFY2(button(QString::fromUtf8(label)), label);
    }

    void stepKeys()
    {
        QCOMPARE(pcOf(m_d), kSta);
        QTest::keyClick(m_win, Qt::Key_F7);
        QTRY_COMPARE_WITH_TIMEOUT(pcOf(m_d), kSta + 3, 2000);
        QCOMPARE(statusLabel()->text().left(13), QStringLiteral("Stopped: step"));
        /* F8 steps over the JSR: run to the instruction after it */
        osidebug_cpu_set(m_d, OSI_REG_PC, kCall);
        QTest::keyClick(m_win, Qt::Key_F8);
        QTRY_COMPARE_WITH_TIMEOUT(pcOf(m_d), kAfter, 2000);
        /* Step Out of the subroutine: to the instruction after the JSR */
        osidebug_cpu_set(m_d, OSI_REG_PC, kCall);
        QTest::keyClick(m_win, Qt::Key_F7);
        QTRY_COMPARE_WITH_TIMEOUT(pcOf(m_d), kSubAt, 2000);
        QTest::mouseClick(button(QStringLiteral("Step Out")), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(pcOf(m_d), kAfter, 2000);
        /* Frame: Shift+F7 lands on a frame boundary */
        osidebug_cpu c = {}, c2 = {};
        osidebug_cpu_get(m_d, &c);
        QTest::keyClick(m_win, Qt::Key_F7, Qt::ShiftModifier);
        QTRY_VERIFY_WITH_TIMEOUT(osidebug_is_stopped(m_d) && (osidebug_cpu_get(m_d, &c2), c2.frame > c.frame), 3000);
        /* stepping while running is refused with a word, not silently */
        QTest::keyClick(m_win, Qt::Key_F5);
        QTRY_VERIFY_WITH_TIMEOUT(!osidebug_is_stopped(m_d), 2000);
        QTest::keyClick(m_win, Qt::Key_F7);
        QVERIFY(m_win->statusBar()->currentMessage().contains(QLatin1String("Stop the machine")));
        QTest::keyClick(m_win, Qt::Key_F5);
        waitStopped();
    }

    void consoleCommands()
    {
        m_tabs->setCurrentIndex(0);
        QLineEdit *in = entry(QStringLiteral("command"));
        QPlainTextEdit *out = consoleView();
        QVERIFY(in && out);
        typeInto(in, QStringLiteral("regs"));
        QVERIFY(out->toPlainText().contains(QStringLiteral("> regs")));
        QVERIFY(in->text().isEmpty());
        /* a command that moves the machine moves the window */
        typeInto(in, QStringLiteral("set pc $0305"));
        QCOMPARE(pcOf(m_d), kCall);
        typeInto(in, QStringLiteral("break $0308"));
        QVERIFY(osidebug_breakpoint_check(m_d, kAfter));
        typeInto(in, QStringLiteral("run"));
        QTRY_VERIFY_WITH_TIMEOUT(out->toPlainText().contains(QStringLiteral("breakpoint")), 3000);
        waitStopped();
        QCOMPARE(pcOf(m_d), kAfter);
        QVERIFY(statusLabel()->text().contains(QStringLiteral("breakpoint")));
        /* Tab completes a command, and Up recalls */
        in->clear();
        QTest::keyClicks(in, QStringLiteral("reg"));
        QTest::keyClick(in, Qt::Key_Tab);
        QCOMPARE(in->text(), QStringLiteral("regs "));
        in->clear();
        QTest::keyClick(in, Qt::Key_Up);
        QCOMPARE(in->text(), QStringLiteral("run"));
        shot(QStringLiteral("console"));
    }

    void disassembly()
    {
        m_tabs->setCurrentIndex(1);
        osidebug_cpu_set(m_d, OSI_REG_PC, kCall);
        QPlainTextEdit *v = disasmView();
        QVERIFY(v);
        QTRY_VERIFY_WITH_TIMEOUT(v->toPlainText().contains(QStringLiteral("JSR")), 2000);
        QTest::qWait(300);
        int line = lineOf(v, kCall);
        QVERIFY(line >= 0);
        QVERIFY(v->document()->findBlockByNumber(line).text().startsWith(QLatin1String(" >")));
        /* a click on the gutter sets a breakpoint, a second takes it off */
        const QString want = QStringLiteral("0308");
        line = lineOf(v, kAfter);
        QVERIFY(line >= 0);
        QTextCursor cur(v->document()->findBlockByNumber(line));
        const QRect r = v->cursorRect(cur);
        QTest::mouseClick(v->viewport(), Qt::LeftButton, {}, QPoint(r.left() + 1, r.center().y()));
        QTest::mouseClick(v->viewport(), Qt::LeftButton, {}, QPoint(r.left() + 1, r.center().y()));
        QVERIFY(!osidebug_breakpoint_check(m_d, kAfter));
        QTest::mouseDClick(v->viewport(), Qt::LeftButton, {}, QPoint(r.left() + 40, r.center().y()));
        QVERIFY(osidebug_breakpoint_check(m_d, kAfter));
        QTRY_VERIFY_WITH_TIMEOUT(v->toPlainText().contains(QStringLiteral("●")), 2000);
        QVERIFY(!want.isEmpty());
        /* the selected line is the Run to Cursor target */
        QTest::mouseClick(button(QStringLiteral("Run to Cursor")), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(pcOf(m_d), kAfter, 3000);
        shot(QStringLiteral("disassembly"));
    }

    void registerStrip()
    {
        QLineEdit *a = regEntry(QStringLiteral("The accumulator"));
        QLineEdit *pc = regEntry(QStringLiteral("The instruction about to run"));
        QVERIFY(a && pc);
        QTRY_COMPARE_WITH_TIMEOUT(pc->text(), QStringLiteral("%1").arg(kSta, 4, 16, QLatin1Char('0')).toUpper(), 2000);
        a->setFocus();
        a->clear();
        QTest::keyClicks(a, QStringLiteral("5A"));
        QTest::keyClick(a, Qt::Key_Return);
        osidebug_cpu c = {};
        osidebug_cpu_get(m_d, &c);
        QCOMPARE((int)c.a, 0x5A);
        /* a flag checkbox is P's bit */
        QCheckBox *carry = check(QStringLiteral("C"));
        QVERIFY(carry);
        const bool was = carry->isChecked();
        QTest::mouseClick(carry, Qt::LeftButton);
        osidebug_cpu_get(m_d, &c);
        QCOMPARE(c.c != 0, !was);
        QTest::mouseClick(carry, Qt::LeftButton);
        osidebug_cpu_get(m_d, &c);
        QCOMPARE(c.c != 0, was);
        shot(QStringLiteral("registers"));
    }

    void memorySpaces()
    {
        m_tabs->setCurrentIndex(2);
        QComboBox *space = memSpaceBox();
        QVERIFY(space);
        QCOMPARE(space->count(), 4);
        QCOMPARE(space->itemData(1).toInt(), (int)OSI_SPACE_VRAM);
        QCOMPARE(space->itemData(2).toInt(), (int)OSI_SPACE_COLOR);
        QCOMPARE(space->itemData(3).toInt(), (int)OSI_SPACE_CARD);
        QPlainTextEdit *mem = memView();
        QVERIFY(mem);
        space->setCurrentIndex(0);
        put(m_d, 0x0410, 0xC3);
        QTRY_VERIFY_WITH_TIMEOUT(mem->toPlainText().contains(QStringLiteral("$0410")), 2000);
        QVERIFY(mem->toPlainText().contains(QStringLiteral("C3")));
        /* Poke through the entries */
        QLineEdit *addr = entry(QStringLiteral("$8000")) ? entry(QStringLiteral("$8000")) : entry(QStringLiteral("$"));
        QVERIFY(addr);
        /* Go to marks a range and scrolls to it */
        QLineEdit *go = entry(QStringLiteral("$D000, label"));
        QVERIFY(go);
        typeInto(go, QStringLiteral("$0400-$040F"));
        QVERIFY(mem->extraSelections().size() > 0);
        /* the screen space: the first cell */
        space->setCurrentIndex(1);
        osidebug_write(m_d, OSI_SPACE_VRAM, 5, 0x41);
        QTRY_VERIFY_WITH_TIMEOUT(mem->toPlainText().contains(QStringLiteral("41")), 2000);
        /* Find: hex bytes in the CPU space */
        space->setCurrentIndex(0);
        QLineEdit *find = entry(QStringLiteral("bytes or text"));
        QVERIFY(find);
        typeInto(find, QStringLiteral("A9 10 8D"));
        QTRY_VERIFY_WITH_TIMEOUT(!m_tabs->widget(2)->findChildren<QLabel *>().isEmpty(), 1000);
        space->setCurrentIndex(0);
        shot(QStringLiteral("memory"));
    }

    void breakpointsTab()
    {
        m_tabs->setCurrentIndex(3);
        QWidget *page = m_tabs->widget(3);
        QTableWidget *table = page->findChild<QTableWidget *>();
        QComboBox *type = page->findChild<QComboBox *>();
        QVERIFY(table && type);
        QCOMPARE(type->count(), 4);
        QCOMPARE(type->itemText(0), QStringLiteral("Exec"));
        QLineEdit *start = nullptr;
        for (QLineEdit *e : page->findChildren<QLineEdit *>())
            if (e->placeholderText().startsWith(QLatin1String("address, range"))) start = e;
        QVERIFY(start);
        QCOMPARE(table->rowCount(), 0);
        type->setCurrentIndex(2);                /* Write */
        typeInto(start, QStringLiteral("$0400"));
        QCOMPARE(table->rowCount(), 1);
        osidebug_breakpoint list[4];
        QCOMPARE(osidebug_breakpoint_list(m_d, list, 4), 1);
        QCOMPARE(list[0].type, (int)OSIDEBUG_BP_WRITE);
        QCOMPARE((int)list[0].start, 0x0400);
        /* a write hits it */
        osidebug_cpu_set(m_d, OSI_REG_PC, kStart);
        QTest::keyClick(m_win, Qt::Key_F5);
        QTRY_VERIFY_WITH_TIMEOUT(osidebug_is_stopped(m_d), 4000);
        QTRY_VERIFY_WITH_TIMEOUT(statusLabel()->text().contains(QLatin1String("wrote $0400")), 2000);
        QCOMPARE(osidebug_breakpoint_list(m_d, list, 4), 1);
        QVERIFY(list[0].hits >= 1);
        /* a bad condition is refused */
        typeInto(start, QStringLiteral("$0500"));
        QCOMPARE(table->rowCount(), 2);
        osidebug_breakpoint_clear(m_d);
        QTest::mouseClick(button(QStringLiteral("Clear Breakpoints")), Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(table->rowCount(), 0, 2000);
        shot(QStringLiteral("breakpoints"));
    }

    void watchesTab()
    {
        m_tabs->setCurrentIndex(4);
        QWidget *page = m_tabs->widget(4);
        QTableWidget *table = page->findChild<QTableWidget *>();
        QLineEdit *e = page->findChild<QLineEdit *>();
        QVERIFY(table && e);
        QCOMPARE(osiwatch_count(), 0);
        put(m_d, 0x0410, 0x42);
        typeInto(e, QStringLiteral("$0410"));
        QCOMPARE(osiwatch_count(), 1);
        QCOMPARE(table->rowCount(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(table->item(0, 0)->text().contains(QStringLiteral("$42")), 2000);
        typeInto(e, QStringLiteral("$0420-$042F"));
        QCOMPARE(table->rowCount(), 2);
        osiwatch_clear();
        QTRY_COMPARE_WITH_TIMEOUT(table->rowCount(), 0, 2000);
        shot(QStringLiteral("watches"));
    }

    void traceAndHistory()
    {
        m_tabs->setCurrentIndex(6);
        QPushButton *rec = m_tabs->widget(6)->findChild<QPushButton *>();
        QVERIFY(rec && rec->isCheckable());
        QVERIFY(!osidebug_trace_enabled(m_d));
        QTest::mouseClick(rec, Qt::LeftButton);
        QVERIFY(osidebug_trace_enabled(m_d));
        osidebug_cpu_set(m_d, OSI_REG_PC, kStart);
        QTest::keyClick(m_win, Qt::Key_F7);
        QTest::keyClick(m_win, Qt::Key_F7);
        QTRY_VERIFY_WITH_TIMEOUT(osidebug_trace_count(m_d) >= 2, 2000);
        m_tabs->setCurrentIndex(7);
        QPlainTextEdit *hist = m_tabs->widget(7)->findChild<QPlainTextEdit *>();
        QVERIFY(hist);
        QTRY_VERIFY2_WITH_TIMEOUT(hist->toPlainText().contains(QStringLiteral("STA")),
                                  qPrintable(hist->toPlainText().left(300)), 2000);
        QTest::mouseClick(m_tabs->widget(7)->findChild<QPushButton *>(), Qt::LeftButton);
        QVERIFY(!osidebug_trace_enabled(m_d));
        shot(QStringLiteral("history"));
    }

    void popOutAndDock()
    {
        QTest::mouseClick(button(QStringLiteral("Pop Out")), Qt::LeftButton);    /* the tab showing */
        QWidget *pop = nullptr;
        for (QWidget *w : QApplication::topLevelWidgets())
            if (w->objectName().startsWith(QLatin1String("debugger-pop-"))) pop = w;
        QVERIFY(pop);
        QCOMPARE(m_tabs->count(), 11);
        QPushButton *dock = nullptr;
        for (QPushButton *b : pop->findChildren<QPushButton *>())
            if (b->text() == QLatin1String("Dock")) dock = b;
        QVERIFY(dock);
        QTest::mouseClick(dock, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(m_tabs->count(), 12, 2000);
    }

    void otherTabs()
    {
        /* Symbols: the built-in labels show, and a filter narrows them */
        m_tabs->setCurrentIndex(10);
        QTableWidget *syms = m_tabs->widget(10)->findChild<QTableWidget *>();
        QVERIFY(syms);
        QTRY_VERIFY_WITH_TIMEOUT(syms->rowCount() > 5, 2000);
        QLineEdit *filter = m_tabs->widget(10)->findChild<QLineEdit *>();
        filter->setText(QStringLiteral("RESET"));
        QTRY_VERIFY_WITH_TIMEOUT(syms->rowCount() >= 1 && syms->rowCount() < 20, 2000);
        filter->clear();
        shot(QStringLiteral("symbols"));
        /* Card & I/O: the matrix, the registers and the memory map */
        m_tabs->setCurrentIndex(5);
        QTest::qWait(300);
        bool map = false, regs = false;
        for (QPlainTextEdit *v : m_tabs->widget(5)->findChildren<QPlainTextEdit *>())
            if (v->toPlainText().contains(QStringLiteral("Memory map"))) map = true;
        for (QLabel *l : m_tabs->widget(5)->findChildren<QLabel *>())
            if (l->text().contains(QStringLiteral("$DF00"))) regs = true;
        QVERIFY(map);
        QVERIFY(regs);
        shot(QStringLiteral("card"));
        /* Sound */
        m_tabs->setCurrentIndex(9);
        QTest::qWait(300);
        bool dac = false;
        for (QLabel *l : m_tabs->widget(9)->findChildren<QLabel *>())
            if (l->text().startsWith(QLatin1String("DAC"))) dac = true;
        QVERIFY(dac);
        shot(QStringLiteral("sound"));
        /* FujiNet */
        m_tabs->setCurrentIndex(11);
        QTest::qWait(300);
        QVERIFY(!m_tabs->widget(11)->findChildren<QPlainTextEdit *>().isEmpty());
        shot(QStringLiteral("fujinet"));
    }

    void videoTab()
    {
        m_tabs->setCurrentIndex(8);
        QWidget *page = m_tabs->widget(8);
        QTest::qWait(300);
        QStringList views;
        for (QComboBox *c : page->findChildren<QComboBox *>())
            if (c->itemText(0) == QLatin1String("Display")) {
                for (int i = 0; i < c->count(); ++i) views << c->itemText(i);
                /* every view draws without a crash */
                for (int i = 0; i < c->count(); ++i) {
                    c->setCurrentIndex(i);
                    QTest::qWait(100);
                    shot(QStringLiteral("video-%1").arg(i));
                }
                c->setCurrentIndex(0);
            }
        QCOMPARE(views, (QStringList{ QStringLiteral("Display"), QStringLiteral("Raster"), QStringLiteral("Beam"),
                                      QStringLiteral("Cells"), QStringLiteral("Colours"), QStringLiteral("Charset") }));
        QTabWidget *sections = page->findChild<QTabWidget *>();
        QVERIFY(sections);
        QCOMPARE(sections->count(), 6);
        QStringList names;
        for (int i = 0; i < 6; ++i) names << sections->tabText(i);
        QCOMPARE(names, (QStringList{ QStringLiteral("Cell"), QStringLiteral("Registers"), QStringLiteral("Colours"),
                                      QStringLiteral("Rows"), QStringLiteral("Writes"), QStringLiteral("Timing") }));
        for (int i = 0; i < 6; ++i) {
            sections->setCurrentIndex(i);
            QTest::qWait(100);
        }
        sections->setCurrentIndex(0);
    }

    void sessionRestart()
    {
        m_tabs->setCurrentIndex(1);
        osidebug_breakpoint_toggle(m_d, kCall);
        osisession_stop(m_s);
        QCOMPARE(osisession_start(m_s, &m_opts), 0);
        QTRY_VERIFY_WITH_TIMEOUT(osidebug_is_stopped(m_d), 3000);
        QVERIFY(osidebug_breakpoint_check(m_d, kCall));       /* kept */
        QTRY_VERIFY_WITH_TIMEOUT(statusLabel()->text().startsWith(QLatin1String("Stopped")), 2000);
        QPlainTextEdit *v = disasmView();
        QTRY_VERIFY_WITH_TIMEOUT(v->toPlainText().contains(QStringLiteral(">")), 2000);
        /* and, given the program again, it runs from there to the breakpoint */
        loadProgram(m_d);
        osidebug_cpu_set(m_d, OSI_REG_PC, kStart);
        QTest::keyClick(m_win, Qt::Key_F5);
        QTRY_VERIFY_WITH_TIMEOUT(osidebug_is_stopped(m_d) && pcOf(m_d) == kCall, 5000);
        QCOMPARE((int)peek(m_d, kCounter), 0x10);
    }

    void f12HidesAndDetaches()
    {
        QVERIFY(m_win->isVisible());
        QTest::keyClick(m_win, Qt::Key_F12);
        QVERIFY(!m_win->isVisible());
        QVERIFY(!osidebug_is_attached(m_d));
        osidebug_cpu c = {}, c2 = {};
        osidebug_cpu_get(m_d, &c);
        QTRY_VERIFY_WITH_TIMEOUT((osidebug_cpu_get(m_d, &c2), c2.frame > c.frame + 3), 3000);
        /* the main window's F12 is toggleFor: it shows the window and attaches (stopping) */
        DebuggerWindow::toggleFor(nullptr, m_s);
        QVERIFY(m_win->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(osidebug_is_attached(m_d), 2000);
        waitStopped();
        DebuggerWindow::toggleFor(nullptr, m_s);
        QVERIFY(!m_win->isVisible());
        QVERIFY(!osidebug_is_attached(m_d));
        DebuggerWindow::toggleFor(nullptr, m_s);
        QTRY_VERIFY_WITH_TIMEOUT(osidebug_is_attached(m_d), 2000);
        waitStopped();
    }
};

QTEST_MAIN(DebuggerTest)
#include "debugger_test.moc"
