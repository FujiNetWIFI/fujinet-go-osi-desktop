/*
 * MainWindow -- see MainWindow.h.
 *
 * Plain Qt6 Widgets, deliberately not KDE Frameworks: it picks up Breeze
 * through the platform theme anyway, and staying framework-free keeps this
 * frontend usable outside a KDE session.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "MainWindow.h"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QStatusBar>
#include <QUrl>
#include <QVBoxLayout>

#include "DisplayWidget.h"
#include "FujiNetWindows.h"
#include "KeyForward.h"
#include "SettingsDialog.h"
#include "SoftDisplayWidget.h"
#include "controllers/ControllersWindow.h"
#include "debugger/DebuggerWindow.h"
#include "help/HelpWindow.h"

namespace {

const char *const kDiskFilter =
    "OS-65D disk images (*.65d *.os5 *.zip *.65D *.OS5 *.ZIP);;All files (*)";
const char *const kTapeFilter =
    "Cassette files (*.bas *.lod *.txt *.BAS *.LOD *.TXT);;All files (*)";

QString local(const char *s) { return QString::fromUtf8(s ? s : ""); }

bool envOn(const char *name)
{
    const QByteArray v = qgetenv(name);
    return !v.isEmpty() && v[0] != '0';
}

/* A status line that elides instead of widening the window. */
class ElidedLabel : public QLabel {
public:
    QSize minimumSizeHint() const override { return QSize(40, QLabel::minimumSizeHint().height()); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const QRect r = contentsRect();
        p.setPen(palette().color(foregroundRole()));
        p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(text(), Qt::ElideRight, r.width()));
    }
};

/* A refusal with a Help button that opens the topic that explains it. */
void warnWithHelp(QWidget *parent, const QString &title, const QString &text, const QString &helpContext)
{
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::Ok, parent);
    QPushButton *help = box.addButton(QStringLiteral("Help"), QMessageBox::HelpRole);
    box.exec();
    if (box.clickedButton() == help) osiHelpShow(parent, helpContext);
}

} // namespace

MainWindow::MainWindow(osisession *session, QWidget *parent)
    : QMainWindow(parent), m_session(session)
{
    setWindowTitle(QStringLiteral("FujiNet Go OSI"));
    setProperty("osiHelpContext", QStringLiteral("main"));
    /* 4:3 at 972 x 729, and the chrome */
    resize(972, 729 + 60);
    setAcceptDrops(true);

    auto *central = new QWidget;
    m_stack = new QVBoxLayout(central);
    m_stack->setContentsMargins(0, 0, 0, 0);
    m_stack->setSpacing(0);

    if (envOn("OSI_SOFTWARE_DISPLAY")) {
        /* a rig with no usable GPU (a private Xvnc: its GL swap stalls the
         * event loop to one turn a second) paints in software from the start */
        auto *soft = new SoftDisplayWidget(session, central);
        m_display = soft;
        m_stack->addWidget(soft, 1);
        setCentralWidget(central);
    } else {
        auto *gpu = new DisplayWidget(session, central);
        m_display = gpu;
        m_stack->addWidget(gpu, 1);
        setCentralWidget(central);
        /* No usable GPU device: fall back to painting in software */
        connect(gpu, &QRhiWidget::renderFailed, this, &MainWindow::useSoftwareDisplay, Qt::QueuedConnection);
    }

    m_dot = new QLabel(QStringLiteral("●"));
    auto *status = new ElidedLabel;
    status->setText(QStringLiteral("Starting..."));
    status->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_status = status;
    m_lock = new QLabel;
    m_mode = new QLabel;
    m_tape = new QLabel;
    m_paste = new QLabel;
    statusBar()->addWidget(m_dot);
    statusBar()->addWidget(m_status, 1);
    for (QLabel *l : { m_paste, m_tape, m_lock, m_mode }) statusBar()->addPermanentWidget(l);

    m_toast = new QLabel(this);
    m_toast->setWordWrap(true);
    m_toast->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_toast->setAlignment(Qt::AlignCenter);
    m_toast->setStyleSheet(QStringLiteral(
        "background: rgba(30, 30, 30, 235); color: white; border-radius: 8px; padding: 8px 14px;"));
    m_toast->hide();
    m_toastTimer.setSingleShot(true);
    connect(&m_toastTimer, &QTimer::timeout, m_toast, &QWidget::hide);

    buildMenus();
    applyPicture();

    /* One timer for the news the other threads leave: the gamepad thread
     * cannot call into Qt, so it posts system actions and gamepad events and
     * this takes them. */
    m_padGen = osisession_gamepad_generation(session);
    connect(&m_tick, &QTimer::timeout, this, &MainWindow::tick);
    m_tick.start(100);
    updateStatus();
}

/* ---- starting ------------------------------------------------------------- */

void MainWindow::start()
{
    if (osisession_start(m_session, nullptr) != 0)
        QMessageBox::warning(this, QStringLiteral("Cannot Start the Challenger"),
                             local(osisession_last_error(m_session)));
    osisession_set_key_mode(m_session, osisession_get_int(m_session, "key_mode", OSI_KEYMODE_TYPING));
    /* the frame's size is known only now */
    applyPicture();
    m_display->widget()->setFocus();
    updateStatus();
    syncMenus();
    openAtLaunch();
}

/* The env hooks that open the other windows at launch, once the event loop
 * runs: attaching the debugger before the machine exists would not stop it. */
void MainWindow::openAtLaunch()
{
    if (envOn("OSI_OPEN_CONTROLLERS"))
        QTimer::singleShot(0, this, [this] { toggleControllers(); });
    if (envOn("OSI_OPEN_DEBUGGER"))
        QTimer::singleShot(0, this, [this] { DebuggerWindow::showFor(this, m_session); });
    if (envOn("OSI_OPEN_SETTINGS"))
        QTimer::singleShot(0, this, &MainWindow::showSettings);
}

/* ---- menus ---------------------------------------------------------------- */

void MainWindow::buildMenus()
{
    QMenu *file = menuBar()->addMenu(QStringLiteral("&File"));
    file->addAction(QStringLiteral("&Import Disk to SD…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I), this,
                    &MainWindow::importToSd);
    file->addAction(QStringLiteral("Open &SD Folder"), this, &MainWindow::openSdFolder);
    file->addSeparator();
    QMenu *tape = file->addMenu(QStringLiteral("&Cassette"));
    tape->addAction(QStringLiteral("&Play Tape…"), this, &MainWindow::playTape);
    m_recordAction = tape->addAction(QStringLiteral("&Record"), this, [this] {
        osisession_tape_record(m_session);
        toast(QStringLiteral("Recording: SAVE in BASIC now"));
        updateStatus();
    });
    m_stopAction = tape->addAction(QStringLiteral("S&top"), this, [this] {
        osisession_tape_stop(m_session);
        updateStatus();
    });
    m_saveTapeAction = tape->addAction(QStringLiteral("&Save Recording…"), this, &MainWindow::saveTape);
    connect(tape, &QMenu::aboutToShow, this, &MainWindow::syncMenus);
    file->addSeparator();
    file->addAction(QStringLiteral("&Quit"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Q), this,
                    [this] { close(); });

    QMenu *edit = menuBar()->addMenu(QStringLiteral("&Edit"));
    edit->addAction(QStringLiteral("&Copy Screen Text"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C), this,
                    &MainWindow::copyScreenText);
    edit->addAction(QStringLiteral("&Paste"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_V), this,
                    &MainWindow::pasteText);
    m_cancelPasteAction = edit->addAction(QStringLiteral("Ca&ncel Paste"), this, [this] {
        osisession_paste_cancel(m_session);
        updateStatus();
    });
    connect(edit, &QMenu::aboutToShow, this, &MainWindow::syncMenus);

    QMenu *machine = menuBar()->addMenu(QStringLiteral("&Machine"));
    /* Break acts through its key binding too (Pause by default, remappable);
     * the menu shows the bound key and does not claim it as a shortcut, so
     * the binding stays the one that acts. */
    m_breakAction = machine->addAction(QStringLiteral("&Break"), this, [this] {
        osisession_break(m_session);
        toast(QStringLiteral("BREAK"));
    });
    machine->addAction(QStringLiteral("Power &Cycle"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R), this,
                       [this] { restartSession(); });
    machine->addSeparator();
    m_pauseAction = machine->addAction(QStringLiteral("&Pause"));
    m_pauseAction->setCheckable(true);
    connect(m_pauseAction, &QAction::triggered, this, [this](bool on) {
        osisession_set_paused(m_session, on ? 1 : 0);
        updateStatus();
    });
    m_lockAction = machine->addAction(QStringLiteral("SHIFT &LOCK"));
    m_lockAction->setCheckable(true);
    connect(m_lockAction, &QAction::triggered, this, [this](bool on) {
        if ((osisession_shift_lock(m_session) != 0) != on) {
            osisession_press(m_session, OSI_TARGET_SHIFT_LOCK, 1);
            osisession_press(m_session, OSI_TARGET_SHIFT_LOCK, 0);
        }
        updateStatus();
    });
    machine->addSeparator();
    auto *modes = new QActionGroup(this);
    m_typingAction = machine->addAction(QStringLiteral("&Typing Keys"));
    m_positionalAction = machine->addAction(QStringLiteral("P&ositional Keys"));
    for (QAction *a : { m_typingAction, m_positionalAction }) {
        a->setCheckable(true);
        modes->addAction(a);
    }
    connect(m_typingAction, &QAction::triggered, this, [this] { setKeyMode(OSI_KEYMODE_TYPING); });
    connect(m_positionalAction, &QAction::triggered, this, [this] { setKeyMode(OSI_KEYMODE_POSITIONAL); });
    connect(machine, &QMenu::aboutToShow, this, &MainWindow::syncMenus);
    machine->addSeparator();
    machine->addAction(QStringLiteral("P&references…"), QKeySequence(Qt::CTRL | Qt::Key_Comma), this,
                       &MainWindow::showSettings);

    QMenu *view = menuBar()->addMenu(QStringLiteral("&View"));
    view->addAction(QStringLiteral("&Controllers"), QKeySequence(Qt::Key_F9), this, &MainWindow::toggleControllers);
    view->addAction(QStringLiteral("&Debugger"), QKeySequence(Qt::Key_F12), this,
                    [this] { DebuggerWindow::toggleFor(this, m_session); });
    view->addSeparator();
    view->addAction(QStringLiteral("&Full Screen"), QKeySequence(Qt::Key_F11), this, [this] {
        if (isFullScreen()) showNormal(); else showFullScreen();
    });

    QMenu *fuji = menuBar()->addMenu(QStringLiteral("F&ujiNet"));
    fuji->addAction(QStringLiteral("Open &Web UI"), this, [this] {
        if (osisession_fujinet_external(m_session)) {
            toast(QStringLiteral("FujiNet is external: use its own web UI"));
            return;
        }
        if (!osisession_fujinet_running(m_session)) {
            toast(QStringLiteral("FujiNet is off (Preferences ▸ FujiNet)"));
            return;
        }
        fujinet_config_show(this, m_session);
    });
    fuji->addAction(QStringLiteral("Console &Log"), this, [this] {
        if (osisession_fujinet_external(m_session)) {
            toast(QStringLiteral("FujiNet is external: see its own console"));
            return;
        }
        fujinet_log_show(this, m_session);
    });
    fuji->addAction(QStringLiteral("&Restart FujiNet"), this, [this] {
        restartSession();
        toast(QStringLiteral("FujiNet restarted"));
    });

    QMenu *help = menuBar()->addMenu(QStringLiteral("&Help"));
    QAction *helpAct = help->addAction(QStringLiteral("FujiNet Go OSI &Help"));
    helpAct->setShortcuts({ QKeySequence(Qt::Key_F1), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H) });
    helpAct->setShortcutContext(Qt::ApplicationShortcut);
    addAction(helpAct);
    connect(helpAct, &QAction::triggered, this, [this] {
        osiHelpFor(QApplication::activeWindow() ? QApplication::activeWindow() : this);
    });
    help->addSeparator();
    help->addAction(QStringLiteral("&About FujiNet Go OSI"), this, &MainWindow::showAbout);
    syncMenus();
}

/* The bound keys of BREAK as the menu's shortcut text (they follow a
 * rebinding), and the state of the checkable items. */
void MainWindow::syncMenus()
{
    const osi_binding b = osisession_binding_get(m_session, OSI_TARGET_BREAK);
    char key[48] = "";
    if (b.keysym) osisession_keysym_name(b.keysym, key, sizeof key);
    const QString text = QStringLiteral("&Break");
    m_breakAction->setText(key[0] ? text + QLatin1Char('\t') + local(key) : text);
    m_pauseAction->setChecked(osisession_is_paused(m_session) != 0);
    m_lockAction->setChecked(osisession_shift_lock(m_session) != 0);
    const bool pos = osisession_key_mode(m_session) == OSI_KEYMODE_POSITIONAL;
    m_typingAction->setChecked(!pos);
    m_positionalAction->setChecked(pos);
    osi_tape_state ts;
    osisession_tape_state(m_session, &ts);
    m_recordAction->setEnabled(!ts.recording);
    m_stopAction->setEnabled(ts.playing || ts.recording);
    m_saveTapeAction->setEnabled(ts.recorded > 0);
    m_cancelPasteAction->setEnabled(osisession_paste_pending(m_session) > 0);
}

void MainWindow::setKeyMode(int mode)
{
    osisession_set_key_mode(m_session, mode);
    osisession_set_int(m_session, "key_mode", mode);
    updateStatus();
}

void MainWindow::showAbout()
{
    QMessageBox::about(this, QStringLiteral("About FujiNet Go OSI"),
        QStringLiteral("<b>FujiNet Go OSI</b> %1<br><br>"
                       "The Ohio Scientific Challenger 1P with a FujiNet card on J1.<br><br>"
                       "The Challenger's board, its 6502 and the Model 630 are modelled on MAME's Ohio "
                       "Scientific driver (Dirk Best and the MAME team), transposed to C. The FujiNet "
                       "firmware and the card are by Thomas Cherryhomes and the FujiNet contributors "
                       "(GPL-3.0-or-later).<br><br>"
                       "Copyright &copy; 2026 Thomas Cherryhomes -- GPL-3.0-or-later<br>"
                       "<a href=\"https://fujinet.online/\">fujinet.online</a> &middot; "
                       "<a href=\"https://github.com/FujiNetWIFI/fujinet-go-osi-desktop/issues\">"
                       "Report an issue</a>")
            .arg(QStringLiteral(OSI_VERSION_STRING)));
}

/* ---- picture, settings ----------------------------------------------------- */

void MainWindow::showSettings()
{
    const bool restart = SettingsDialog::run(this, m_session);
    applyPicture();
    syncMenus();
    m_display->widget()->setFocus();
    if (restart) restartSession();
}

void MainWindow::useSoftwareDisplay()
{
    if (dynamic_cast<SoftDisplayWidget *>(m_display)) return;
    auto *old = m_display->widget();
    auto *soft = new SoftDisplayWidget(m_session, centralWidget());
    m_display = soft;
    m_stack->replaceWidget(old, soft);
    delete old;   /* the GPU display, which stops its feed */
    applyPicture();
    soft->setFocus();
}

void MainWindow::applyPicture()
{
    const bool tv = osisession_get_int(m_session, "aspect", 0) == 0;
    const bool smooth = osisession_get_int(m_session, "smooth", 0) != 0;
    int num = 4, den = 3;
    osisession_display_aspect(osisession_get_int(m_session, "display_area", OSI_AREA_TV), tv ? 0 : 1, &num, &den);
    m_display->setAspect(num, den);
    m_display->setSmooth(smooth);
}

/* A machine option changed: a power cycle with the new settings (a full
 * restart when FujiNet, audio or the gamepads were switched). */
void MainWindow::restartSession()
{
    if (osisession_restart(m_session) != 0)
        QMessageBox::warning(this, QStringLiteral("Restart failed"), local(osisession_last_error(m_session)));
    else
        toast(QStringLiteral("Power cycled"));
    osisession_set_key_mode(m_session, osisession_get_int(m_session, "key_mode", OSI_KEYMODE_TYPING));
    applyPicture();
    osiControllersRefresh();
    updateStatus();
    syncMenus();
}

void MainWindow::toggleControllers()
{
    osiControllersToggle(this, m_session);
}

/* ---- the timer ---------------------------------------------------------------- */

void MainWindow::tick()
{
    drainSysactions();
    if (++m_ticks % 3 == 0) pollGamepads();
    updateStatus();
}

void MainWindow::drainSysactions()
{
    int sa;
    while (osisession_sysaction_take(m_session, &sa)) runSysaction(sa);
}

void MainWindow::runSysaction(int sa)
{
    switch (sa) {
    case OSI_SYSACT_POWER_CYCLE:
        restartSession();
        break;
    case OSI_SYSACT_DEBUG_STOP:
        DebuggerWindow::showFor(this, m_session);
        break;
    default: break;
    }
}

void MainWindow::pollGamepads()
{
    const unsigned gen = osisession_gamepad_generation(m_session);
    if (gen == m_padGen) return;
    m_padGen = gen;
    char msg[160];
    if (osisession_gamepad_last_event(m_session, msg, sizeof msg) > 0) toast(local(msg));
}

void MainWindow::updateStatus()
{
    QString text;
    bool on = false;
    if (!osisession_is_running(m_session)) {
        text = QStringLiteral("Stopped");
    } else {
        char st[160] = "";
        osisession_card_status(m_session, st, sizeof st);
        on = osisession_card_link_up(m_session) == 1;
        text = QStringLiteral("FujiNet: %1").arg(local(st));
        if (osisession_is_paused(m_session)) text = QStringLiteral("Paused — %1").arg(text);
    }
    if (m_status->text() != text) {
        m_status->setText(text);
        m_status->setToolTip(text);
    }
    m_dot->setStyleSheet(on ? QStringLiteral("color: %1;").arg(osiAccentTextColor(this).name())
                            : QStringLiteral("color: gray;"));

    const bool lock = osisession_shift_lock(m_session) != 0;
    m_lock->setText(lock ? QStringLiteral("SHIFT LOCK") : QString());
    m_lock->setStyleSheet(lock ? QStringLiteral("color: %1; font-weight: bold;").arg(osiAccentTextColor(this).name())
                               : QString());
    m_mode->setText(osisession_key_mode(m_session) == OSI_KEYMODE_POSITIONAL ? QStringLiteral("Positional")
                                                                              : QStringLiteral("Typing"));
    osi_tape_state ts;
    osisession_tape_state(m_session, &ts);
    QString tape;
    if (ts.playing) tape = QStringLiteral("Tape: playing %1/%2").arg(ts.pos).arg(ts.len);
    else if (ts.recording) tape = QStringLiteral("Tape: recording %1 bytes").arg(ts.recorded);
    else if (ts.recorded) tape = QStringLiteral("Tape: %1 bytes recorded").arg(ts.recorded);
    m_tape->setText(tape);
    const int pend = osisession_paste_pending(m_session);
    m_paste->setText(pend > 0 ? QStringLiteral("Pasting: %1 left").arg(pend) : QString());
}

/* ---- toasts ---------------------------------------------------------------- */

void MainWindow::toast(const QString &text)
{
    m_toast->setText(text);
    placeToast();
    m_toast->show();
    m_toast->raise();
    m_toastTimer.start(text.size() > 80 ? 6000 : 3500);
}

void MainWindow::placeToast()
{
    const QRect c = centralWidget()->geometry();
    /* one line if it fits, wrapped within the picture otherwise */
    const QMargins pad = m_toast->contentsMargins();
    const int w = qMin(m_toast->fontMetrics().horizontalAdvance(m_toast->text()) + pad.left() + pad.right() + 40,
                       qMin(600, c.width() - 32));
    m_toast->setFixedSize(w, m_toast->heightForWidth(w));
    m_toast->move(c.x() + (c.width() - m_toast->width()) / 2, c.bottom() - m_toast->height() - 16);
}

void MainWindow::resizeEvent(QResizeEvent *e)
{
    QMainWindow::resizeEvent(e);
    if (m_toast->isVisible()) placeToast();
}

/* ---- media, cassette, clipboard --------------------------------------------- */

void MainWindow::importToSd()
{
    const QStringList files = QFileDialog::getOpenFileNames(this, QStringLiteral("Import Disk to SD"), QString(),
                                                            QString::fromUtf8(kDiskFilter));
    int n = 0;
    QString first;
    for (const QString &f : files) {
        char dest[1024];
        if (osisession_import_disk_to_sd(m_session, f.toLocal8Bit().constData(), dest, sizeof dest) != 0) {
            warnWithHelp(this, QStringLiteral("Import failed"),
                         QStringLiteral("%1: %2").arg(QFileInfo(f).fileName(), local(osisession_last_error(m_session))),
                         QStringLiteral("import-sd"));
            continue;
        }
        if (!n++) first = QFileInfo(local(dest)).fileName();
    }
    if (n == 1)
        toast(QStringLiteral("%1 is on the SD host: mount it from CONFIG").arg(first));
    else if (n > 1)
        toast(QStringLiteral("%1 disks are on the SD host: mount them from CONFIG").arg(n));
}

void MainWindow::openSdFolder()
{
    const QString dir = local(osisession_sd_path(m_session));
    QDir().mkpath(dir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void MainWindow::playTape()
{
    const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Play Tape"), QString(),
                                                   QString::fromUtf8(kTapeFilter));
    if (f.isEmpty()) return;
    if (osisession_tape_play(m_session, f.toLocal8Bit().constData()) != 0)
        warnWithHelp(this, QStringLiteral("Cannot play the tape"), local(osisession_last_error(m_session)),
                     QStringLiteral("cassette"));
    else
        toast(QStringLiteral("Playing %1: LOAD in BASIC now").arg(QFileInfo(f).fileName()));
    updateStatus();
}

void MainWindow::saveTape()
{
    const QString f = QFileDialog::getSaveFileName(this, QStringLiteral("Save Recording"), QStringLiteral("tape.bas"),
                                                   QString::fromUtf8(kTapeFilter));
    if (f.isEmpty()) return;
    if (osisession_tape_save(m_session, f.toLocal8Bit().constData()) != 0)
        warnWithHelp(this, QStringLiteral("Cannot save the recording"), local(osisession_last_error(m_session)),
                     QStringLiteral("cassette"));
    else
        toast(QStringLiteral("Saved %1").arg(QFileInfo(f).fileName()));
}

void MainWindow::copyScreenText()
{
    char buf[16384];
    const int n = osisession_screen_text(m_session, buf, sizeof buf);
    if (n <= 0) {
        toast(QStringLiteral("The screen is empty"));
        return;
    }
    QApplication::clipboard()->setText(QString::fromUtf8(buf, n));
    toast(QStringLiteral("Screen text copied"));
}

void MainWindow::pasteText()
{
    const QString text = QApplication::clipboard()->text();
    if (text.isEmpty()) {
        toast(QStringLiteral("The clipboard has no text"));
        return;
    }
    const int n = osisession_paste(m_session, text.toUtf8().constData());
    toast(QStringLiteral("Typing %1 characters").arg(n));
    updateStatus();
}

void MainWindow::loadMedia(const QString &path)
{
    const QByteArray p = path.toLocal8Bit();
    char dest[1024] = "";
    if (osisession_import_media(m_session, p.constData(), dest, sizeof dest) != 0) {
        warnWithHelp(this, QStringLiteral("Import failed"), local(osisession_last_error(m_session)),
                     osisession_media_is_tape(p.constData()) ? QStringLiteral("cassette") : QStringLiteral("import-sd"));
        return;
    }
    if (osisession_media_is_tape(p.constData()))
        toast(QStringLiteral("Playing %1 on the cassette: LOAD in BASIC now").arg(QFileInfo(path).fileName()));
    else if (osisession_media_is_disk(p.constData()))
        toast(QStringLiteral("%1 is on the SD host: mount it from CONFIG").arg(QFileInfo(local(dest)).fileName()));
    else
        toast(QStringLiteral("Copied to FujiNet's SD folder: mount it from CONFIG"));
    updateStatus();
}

void MainWindow::activateFor(const QString &path)
{
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    activateWindow();
    if (!path.isEmpty()) loadMedia(path);
}

/* ---- keys, drops, focus ------------------------------------------------------------- */

/* One host key to the session: the key by position (the unshifted keysym from
 * the scan code), the character it typed, the modifiers and the repeat flag. */
void MainWindow::sendKey(QKeyEvent *e, bool down)
{
    const uint32_t ks = osiKeysymFromQt(e);
    if (!ks) { if (down) QMainWindow::keyPressEvent(e); else QMainWindow::keyReleaseEvent(e); return; }

    if (down) {
        const int sa = osisession_key_sysaction(m_session, ks);
        if (sa >= 0) {
            if (!m_sysactDown[sa]) { m_sysactDown[sa] = true; runSysaction(sa); }
            return;
        }
    } else {
        const int sa = osisession_key_sysaction(m_session, ks);
        if (sa >= 0) { m_sysactDown[sa] = false; return; }
    }
    if (!osiForwardKey(m_session, e, ks, down)) {
        if (down) QMainWindow::keyPressEvent(e); else QMainWindow::keyReleaseEvent(e);
    }
}

void MainWindow::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_F9) { if (!e->isAutoRepeat()) toggleControllers(); return; }
    if (e->key() == Qt::Key_F12) { if (!e->isAutoRepeat()) DebuggerWindow::toggleFor(this, m_session); return; }
    if (osiIsAppKey(e)) { QMainWindow::keyPressEvent(e); return; }
    sendKey(e, true);
}

void MainWindow::keyReleaseEvent(QKeyEvent *e)
{
    if (e->isAutoRepeat()) return;
    if (osiIsAppKey(e)) { QMainWindow::keyReleaseEvent(e); return; }
    sendKey(e, false);
}

bool MainWindow::event(QEvent *e)
{
    if (e->type() == QEvent::WindowDeactivate) {
        osisession_release_all(m_session);
        for (bool &d : m_sysactDown) d = false;
    }
    return QMainWindow::event(e);
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *e)
{
    const QList<QUrl> urls = e->mimeData()->urls();
    for (const QUrl &u : urls) {
        const QString path = u.toLocalFile();
        if (!path.isEmpty()) loadMedia(path);
    }
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    m_tick.stop();
    m_toastTimer.stop();
    QMainWindow::closeEvent(e);
}
