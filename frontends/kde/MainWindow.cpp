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

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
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

const char *const kCartFilter =
    "Channel F cartridges (*.bin *.rom *.osi *.zip *.BIN *.ROM *.OSI *.ZIP);;All files (*)";

QString local(const char *s) { return QString::fromUtf8(s ? s : ""); }

bool envOn(const char *name)
{
    const QByteArray v = qgetenv(name);
    return !v.isEmpty() && v[0] != '0';
}

/* An action whose key works from every window of the app (the Controllers
 * window and the Debugger have the keyboard too). */
QAction *appShortcut(QWidget *owner, QAction *a, const QKeySequence &key)
{
    a->setShortcut(key);
    a->setShortcutContext(Qt::ApplicationShortcut);
    owner->addAction(a);
    return a;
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

int machineSetting(osisession *s)
{
    const int m = osisession_get_int(s, "machine", OSI_MACHINE_OSI);
    return m >= 0 && m < OSI_MACHINE_COUNT ? m : OSI_MACHINE_OSI;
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

    auto *gpu = new DisplayWidget(session, central);
    m_display = gpu;
    m_stack->addWidget(gpu, 1);
    setCentralWidget(central);
    /* No usable GPU device: fall back to painting in software */
    connect(gpu, &QRhiWidget::renderFailed, this, &MainWindow::useSoftwareDisplay, Qt::QueuedConnection);

    m_dot = new QLabel(QStringLiteral("●"));
    auto *status = new ElidedLabel;
    status->setText(QStringLiteral("Starting..."));
    status->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_status = status;
    statusBar()->addWidget(m_dot);
    statusBar()->addWidget(m_status, 1);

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
    if (osisession_start(m_session, nullptr) != 0) {
        const QString why = local(osisession_last_error(m_session));
        if (why.contains(QStringLiteral("BIOS"))) {
            /* the saved cartridge is a game and the BIOS is gone: import it, or
             * go on without the cartridge */
            needsBiosAlert(QStringLiteral("Cannot Start the Console"), why, [this] { start(); },
                           [this] {
                               osisession_set_str(m_session, "cart", "");
                               start();
                           });
        } else {
            QMessageBox::warning(this, QStringLiteral("Cannot Start the Console"), why);
        }
    }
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
    QMenu *machine = menuBar()->addMenu(QStringLiteral("&Machine"));
    machine->addAction(QStringLiteral("&Open Cartridge…"), QKeySequence(Qt::CTRL | Qt::Key_O), this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Open Cartridge"), QString(),
                                                       QString::fromUtf8(kCartFilter));
        if (!f.isEmpty()) openCart(f);
    });
    machine->addAction(QStringLiteral("&Eject Cartridge"), this, [this] {
        if (osisession_eject(m_session) != 0)
            QMessageBox::warning(this, QStringLiteral("Eject failed"), local(osisession_last_error(m_session)));
        else
            toast(QStringLiteral("Cartridge ejected: back to the FujiNet CONFIG"));
        updateStatus();
    });
    machine->addAction(QStringLiteral("&Import Cartridge to SD…"), this, &MainWindow::importToSd);
    machine->addAction(QStringLiteral("Open &SD Folder"), this, &MainWindow::openSdFolder);
    machine->addSeparator();
    machine->addAction(QStringLiteral("Import &BIOS…"), this, [this] { importRoms(false); });
    machine->addAction(QStringLiteral("Import BIOS from a &Folder…"), this, [this] { importRoms(true); });
    machine->addSeparator();
    m_pauseAction = machine->addAction(QStringLiteral("&Pause"));
    m_pauseAction->setCheckable(true);
    connect(m_pauseAction, &QAction::triggered, this, [this](bool on) {
        osisession_set_paused(m_session, on ? 1 : 0);
        updateStatus();
    });
    /* Reset acts through its key binding too (F1 by default, remappable); the
     * menu shows the bound key and does not claim it as a shortcut, so the
     * binding stays the one that acts. */
    m_resetAction = machine->addAction(QStringLiteral("&Reset"), this, [this] {
        osisession_reset(m_session);
        toast(QStringLiteral("Console RESET"));
    });
    machine->addAction(QStringLiteral("Reset to &CONFIG"), QKeySequence(Qt::CTRL | Qt::Key_R), this, [this] {
        if (osisession_reset_to_config(m_session) != 0)
            QMessageBox::warning(this, QStringLiteral("Reset failed"), local(osisession_last_error(m_session)));
        else
            toast(QStringLiteral("Back to the FujiNet CONFIG"));
        updateStatus();
    });
    connect(machine, &QMenu::aboutToShow, this, &MainWindow::syncMenus);
    machine->addSeparator();
    machine->addAction(QStringLiteral("P&references…"), QKeySequence(Qt::CTRL | Qt::Key_Comma), this,
                       &MainWindow::showSettings);
    machine->addSeparator();
    machine->addAction(QStringLiteral("&Quit"), QKeySequence::Quit, this, [this] { close(); });

    QMenu *view = menuBar()->addMenu(QStringLiteral("&View"));
    view->addAction(QStringLiteral("&Controllers"), QKeySequence(Qt::Key_F9), this, &MainWindow::toggleControllers);
    view->addAction(QStringLiteral("&Debugger"), QKeySequence(Qt::Key_F12), this,
                    [this] { DebuggerWindow::toggleFor(this, m_session); });
    view->addSeparator();
    m_tvAction = view->addAction(QStringLiteral("&TV Aspect"));
    m_tvAction->setCheckable(true);
    m_tvAction->setToolTip(QStringLiteral("Show the picture across a 4:3 television, as the console does; "
                                          "off shows square pixels"));
    connect(m_tvAction, &QAction::triggered, this, [this](bool on) {
        /* the family's "aspect": 0 the TV's 4:3, 1 square pixels */
        osisession_set_int(m_session, "aspect", on ? 0 : 1);
        applyPicture();
    });
    m_smoothAction = view->addAction(QStringLiteral("&Smooth Scaling"));
    m_smoothAction->setCheckable(true);
    connect(m_smoothAction, &QAction::triggered, this, [this](bool on) {
        osisession_set_int(m_session, "smooth", on ? 1 : 0);
        applyPicture();
    });
    view->addAction(QStringLiteral("&Fullscreen"), QKeySequence(Qt::Key_F11), this, [this] {
        if (isFullScreen()) showNormal(); else showFullScreen();
    });

    QMenu *fuji = menuBar()->addMenu(QStringLiteral("&FujiNet"));
    fuji->addAction(QStringLiteral("FujiNet &Web UI"), this, [this] {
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

    QMenu *help = menuBar()->addMenu(QStringLiteral("&Help"));
    connect(appShortcut(this, help->addAction(QStringLiteral("FujiNet Go OSI &Help")),
                        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H)),
            &QAction::triggered, this, [this] {
        osiHelpFor(QApplication::activeWindow() ? QApplication::activeWindow() : this);
    });
    help->addSeparator();
    help->addAction(QStringLiteral("&About FujiNet Go OSI"), this, &MainWindow::showAbout);
    syncMenus();
}

/* The bound key of the console's RESET as the menu's shortcut text (it
 * follows a rebinding), and the state of the checkable items. */
void MainWindow::syncMenus()
{
    const osi_binding b = osisession_binding_get(m_session, OSI_TARGET_SWITCH(OSI_SW_RESET));
    char key[48] = "";
    if (b.keysym) osisession_keysym_name(b.keysym, key, sizeof key);
    const QString text = QStringLiteral("&Reset");
    m_resetAction->setText(key[0] ? text + QLatin1Char('\t') + local(key) : text);
    m_pauseAction->setChecked(osisession_is_paused(m_session) != 0);
}

void MainWindow::showAbout()
{
    QMessageBox::about(this, QStringLiteral("About FujiNet Go OSI"),
        QStringLiteral("<b>FujiNet Go OSI</b> %1<br><br>"
                       "The Fairchild Channel F with a built-in FujiNet cartridge.<br><br>"
                       "The console is MAME's Channel F (the driver by Juergen Buchmueller, Frank Palazzolo "
                       "and Sean Riddle; the F8 processor and the cartridge slot by Juergen Buchmueller and "
                       "the MAME team), transposed to C. The FujiNet firmware and the cartridge are by "
                       "Thomas Cherryhomes and the FujiNet contributors (GPL-3.0-or-later). No BIOS or other "
                       "copyrighted ROM is part of the app.<br><br>"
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
}

void MainWindow::applyPicture()
{
    const bool tv = osisession_get_int(m_session, "aspect", 0) == 0;
    const bool smooth = osisession_get_int(m_session, "smooth", 0) != 0;
    int num = 4, den = 3;
    osisession_display_aspect(machineSetting(m_session), tv ? 0 : 1, &num, &den);
    m_display->setAspect(num, den);
    m_display->setSmooth(smooth);
    if (m_tvAction) m_tvAction->setChecked(tv);
    if (m_smoothAction) m_smoothAction->setChecked(smooth);
}

/* A machine option changed: a power cycle with the new settings (a full
 * restart when FujiNet, audio or the gamepads were switched). */
void MainWindow::restartSession()
{
    if (osisession_restart(m_session) != 0) {
        const QString why = local(osisession_last_error(m_session));
        if (why.contains(QStringLiteral("BIOS")))
            needsBiosAlert(QStringLiteral("Restart failed"), why, [this] { restartSession(); },
                           [this] {
                               osisession_set_str(m_session, "cart", "");
                               restartSession();
                           });
        else
            QMessageBox::warning(this, QStringLiteral("Restart failed"), why);
    } else {
        toast(QStringLiteral("Machine options applied (power cycled)"));
    }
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
    if (m_ticks % 5 == 0) checkNeedsBios(false);
    if (m_ticks % 10 == 0) updateStatus();
}

void MainWindow::drainSysactions()
{
    int sa;
    while (osisession_sysaction_take(m_session, &sa)) runSysaction(sa);
}

void MainWindow::runSysaction(int sa)
{
    switch (sa) {
    case OSI_SYSACT_RESET_CONFIG:
        osisession_sysaction(m_session, sa);
        toast(QStringLiteral("Back to the FujiNet CONFIG"));
        updateStatus();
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
    const QString cart = local(osisession_cart_path(m_session));
    if (!osisession_is_running(m_session)) {
        text = QStringLiteral("Stopped");
    } else {
        char st[160];
        osisession_cart_status(m_session, st, sizeof st);
        on = osisession_cart_link_up(m_session) == 1;
        text = QStringLiteral("FujiNet: %1").arg(local(st));
        if (!cart.isEmpty())
            text = QStringLiteral("%1 — %2").arg(QFileInfo(cart).fileName(), text);
        else if (!osisession_cart_booted_game(m_session))
            text = QStringLiteral("CONFIG — %1").arg(text);
        if (osisession_is_paused(m_session)) text = QStringLiteral("Paused — %1").arg(text);
        if (osisession_needs_bios(m_session)) text = QStringLiteral("Needs BIOS — %1").arg(text);
    }
    m_status->setText(text);
    m_status->setToolTip(text);
    m_dot->setStyleSheet(on ? QStringLiteral("color: %1;").arg(osiAccentTextColor(this).name())
                            : QStringLiteral("color: gray;"));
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

/* ---- the BIOS ---------------------------------------------------------------- */

/* The "Needs BIOS" alert: what is missing and why, with Import BIOS…, Help and
 * Not Now. After an import `retry` runs (the thing that was refused, again);
 * Not Now runs `fallback`. Not exec(): this can run from the timer, and a
 * nested event loop would run it again. */
void MainWindow::needsBiosAlert(const QString &title, const QString &why, std::function<void()> retry,
                                std::function<void()> fallback)
{
    if (m_alertOpen) return;
    m_alertOpen = true;
    auto *box = new QMessageBox(QMessageBox::Information, title,
                                QStringLiteral("This needs the console's BIOS"), QMessageBox::NoButton, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(QStringLiteral("%1\n\nThe BIOS is not part of this app. Import your own copy (a file, a "
                                           "zip such as MAME's osi.zip, or a folder) and the console runs it.")
                                .arg(why));
    QPushButton *import = box->addButton(QStringLiteral("Import BIOS…"), QMessageBox::AcceptRole);
    QPushButton *help = box->addButton(QStringLiteral("Help"), QMessageBox::HelpRole);
    box->addButton(QStringLiteral("Not Now"), QMessageBox::RejectRole);
    box->setDefaultButton(import);
    connect(box, &QMessageBox::buttonClicked, this, [this, import, help, retry, fallback](QAbstractButton *b) {
        m_alertOpen = false;
        if (b == help) {
            osiHelpShow(this, QStringLiteral("nobios"));
        } else if (b == import) {
            importAndApply(false, QString(), retry);
        } else if (fallback) {
            fallback();
        }
    });
    connect(box, &QDialog::finished, this, [this] { m_alertOpen = false; });
    box->open();
}

void MainWindow::importRoms(bool folder, const QString &path)
{
    importAndApply(folder, path, nullptr);
}

/* Import, then power-cycle onto what was running when the BIOS had been the
 * missing piece (so CONFIG runs on it), or run `retry`. */
bool MainWindow::importAndApply(bool folder, const QString &path, std::function<void()> retry)
{
    const int machine = machineSetting(m_session);
    const bool had = osisession_have_bios(m_session, machine) != 0;
    if (SettingsDialog::importRoms(this, m_session, folder, path) <= 0) return false;
    const bool has = osisession_have_bios(m_session, machine) != 0;
    if (!osisession_is_running(m_session)) {
        start();
    } else if (retry) {
        retry();
    } else if (!had && has) {
        const QString cart = local(osisession_cart_path(m_session));
        const int rc = cart.isEmpty() ? osisession_reset_to_config(m_session)
                                      : osisession_load_cart(m_session, cart.toLocal8Bit().constData());
        if (rc != 0)
            QMessageBox::warning(this, QStringLiteral("Could not restart"), local(osisession_last_error(m_session)));
        else
            toast(QStringLiteral("BIOS imported: the console was power-cycled to use it"));
    } else {
        toast(QStringLiteral("BIOS imported: it takes effect at the next power cycle"));
    }
    m_needsBiosShown = false;
    updateStatus();
    return true;
}

/* A game met the stand-in on the network (or a FujiNet app called a BIOS
 * routine it lacks): say so once, with the way out. Shown again only after
 * the flag has cleared (a power cycle) and come back, or when forced. */
void MainWindow::checkNeedsBios(bool force)
{
    const bool needs = osisession_needs_bios(m_session) != 0;
    setProperty("osiHelpContext", needs ? QStringLiteral("nobios") : QStringLiteral("main"));
    if (!needs) {
        m_needsBiosShown = false;
        return;
    }
    if (m_needsBiosShown && !force) return;
    m_needsBiosShown = true;
    char why[256] = "";
    osisession_missing_reason(m_session, why, sizeof why);
    needsBiosAlert(QStringLiteral("Needs BIOS"),
                   why[0] ? local(why) : QStringLiteral("The console needs its BIOS to run this."), nullptr, nullptr);
}

/* ---- cartridges -------------------------------------------------------- */

void MainWindow::openCart(const QString &path)
{
    if (osisession_load_cart(m_session, path.toLocal8Bit().constData()) != 0) {
        const QString why = local(osisession_last_error(m_session));
        if (why.contains(QStringLiteral("BIOS"))) {
            m_needsBiosShown = true;
            needsBiosAlert(QStringLiteral("Could not open"), why, [this, path] { openCart(path); }, nullptr);
        } else {
            QMessageBox::warning(this, QStringLiteral("Could not open"), why);
        }
        updateStatus();
        return;
    }
    toast(QStringLiteral("Running %1").arg(QFileInfo(path).fileName()));
    updateStatus();
}

void MainWindow::importToSd()
{
    const QStringList files = QFileDialog::getOpenFileNames(this, QStringLiteral("Import Cartridge to SD"), QString(),
                                                            QString::fromUtf8(kCartFilter));
    int n = 0;
    QString first;
    for (const QString &f : files) {
        char dest[1024];
        if (osisession_import_cart_to_sd(m_session, f.toLocal8Bit().constData(), dest, sizeof dest) != 0) {
            /* the FujiNet cartridge can serve only some images: the Help says which */
            warnWithHelp(this, QStringLiteral("Import failed"),
                         QStringLiteral("%1: %2").arg(QFileInfo(f).fileName(), local(osisession_last_error(m_session))),
                         QStringLiteral("import-sd"));
            continue;
        }
        if (!n++) first = QFileInfo(local(dest)).fileName();
    }
    if (n == 1)
        toast(QStringLiteral("%1 is on the SD host: boot it from CONFIG").arg(first));
    else if (n > 1)
        toast(QStringLiteral("%1 cartridges are on the SD host: boot them from CONFIG").arg(n));
}

void MainWindow::openSdFolder()
{
    const QString dir = local(osisession_sd_path(m_session));
    QDir().mkpath(dir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void MainWindow::loadMedia(const QString &path)
{
    const QByteArray p = path.toLocal8Bit();
    /* a BIOS first: one may well be named .bin, as a cartridge can be */
    if (osisession_media_is_rom(p.constData())) {
        importRoms(false, path);
        return;
    }
    char dest[1024];
    if (osisession_import_media(m_session, p.constData(), dest, sizeof dest) != 0) {
        QMessageBox::warning(this, QStringLiteral("Import failed"), local(osisession_last_error(m_session)));
        return;
    }
    /* a cartridge is copied to the carts folder and opened from there; the
     * rest went to FujiNet's SD folder */
    if (osisession_media_is_cartridge(p.constData()))
        openCart(local(dest));
    else
        toast(QStringLiteral("Copied to FujiNet's SD folder: mount it from CONFIG"));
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

void MainWindow::keyPressEvent(QKeyEvent *e)
{
    if (e->isAutoRepeat()) return;
    if (e->key() == Qt::Key_F9) { toggleControllers(); return; }
    if (e->key() == Qt::Key_F12) { DebuggerWindow::toggleFor(this, m_session); return; }
    if (osiIsAppKey(e)) { QMainWindow::keyPressEvent(e); return; }

    const uint32_t ks = osiKeysymFromQt(e);
    if (!ks) { QMainWindow::keyPressEvent(e); return; }

    const int sa = osisession_key_sysaction(m_session, ks);
    if (sa >= 0) {
        if (!m_sysactDown[sa]) { m_sysactDown[sa] = true; runSysaction(sa); }
        return;
    }
    if (!osisession_key(m_session, ks, 1)) QMainWindow::keyPressEvent(e);
}

void MainWindow::keyReleaseEvent(QKeyEvent *e)
{
    if (e->isAutoRepeat()) return;
    const uint32_t ks = osiKeysymFromQt(e);
    if (!ks) { QMainWindow::keyReleaseEvent(e); return; }
    const int sa = osisession_key_sysaction(m_session, ks);
    if (sa >= 0) { m_sysactDown[sa] = false; return; }
    if (!osisession_key(m_session, ks, 0)) QMainWindow::keyReleaseEvent(e);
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
    if (urls.isEmpty()) return;
    const QString path = urls.first().toLocalFile();
    if (!path.isEmpty()) loadMedia(path);
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    m_tick.stop();
    m_toastTimer.stop();
    QMainWindow::closeEvent(e);
}
