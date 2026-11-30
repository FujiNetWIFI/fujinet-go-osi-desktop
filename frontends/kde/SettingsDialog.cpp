/*
 * SettingsDialog -- see SettingsDialog.h.
 *
 * Pages, as the Help describes them: Machine, Display & Audio, Input,
 * FujiNet. The settings keys are the session's (the shared settings.ini):
 * machine ram_kb cpu_fast basic_fixed has630 series1_dac card card_ram
 * card_floppy boot_fujinet display_area phosphor aspect smooth enable_audio
 * volume key_mode enable_gamepad enable_fujinet fujinet_external
 * fujinet_external_addr, and the bindings.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "SettingsDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <cstring>
#include <string>
#include <vector>

#include "KeyForward.h"
#include "help/HelpWindow.h"

namespace {

QString local(const char *s) { return QString::fromUtf8(s ? s : ""); }

/* A hint under a row: word-wrapped, dimmed. */
QLabel *note(const QString &text)
{
    auto *l = new QLabel(text);
    l->setWordWrap(true);
    l->setStyleSheet(QStringLiteral("color: palette(placeholder-text);"));
    return l;
}

QCheckBox *check(const QString &text, const QString &tip, osisession *s, const char *key, int def)
{
    auto *b = new QCheckBox(text);
    b->setToolTip(tip);
    b->setChecked(osisession_get_int(s, key, def) != 0);
    return b;
}

/* A page that scrolls when the dialog is smaller than it. */
QWidget *scrolled(QWidget *page)
{
    auto *area = new QScrollArea;
    area->setWidget(page);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    return area;
}

/* What needs a power cycle to take effect. */
struct RestartState {
    int vals[16];
    QString addr;
    bool operator==(const RestartState &o) const
    {
        for (int i = 0; i < 16; ++i)
            if (vals[i] != o.vals[i]) return false;
        return addr == o.addr;
    }
};

RestartState restartState(osisession *s)
{
    osisession_start_opts o;
    osisession_default_opts(s, &o);
    RestartState r = { { o.machine, o.ram_kb, o.cpu_fast, o.basic_fixed, o.has630, o.series1_dac, o.area,
                         o.phosphor, o.card, o.card_ram, o.card_floppy, o.boot_fujinet, o.enable_fujinet,
                         o.external_fujinet, o.enable_audio, o.enable_gamepad },
                       local(osisession_get_str(s, "fujinet_external_addr", "")) };
    return r;
}

const char *const kPageContext[] = { "prefs/Machine", "prefs/Display", "prefs/Input", "prefs/FujiNet" };

class PrefsDialog : public QDialog {
public:
    PrefsDialog(QWidget *parent, osisession *session);
    bool restartNeeded() const { return !(m_start == restartState(m_s)); }

protected:
    /* Closing with the external FujiNet switched on and an address that is
     * not host:port would only fail at the restart: say so now. */
    void done(int r) override
    {
        char host[64];
        int port;
        if (m_external->isChecked() &&
            osisession_parse_hostport(m_addr->text().trimmed().toUtf8().constData(), host, sizeof host, &port) != 0) {
            QMessageBox::warning(this, QStringLiteral("External FujiNet"),
                                 QStringLiteral("\"%1\" is not an address:port. Example: 127.0.0.1:%2")
                                     .arg(m_addr->text()).arg(OSISESSION_BOIP_PORT));
            m_addr->setFocus();
            return;
        }
        osisession_gamepad_capture_cancel(m_s);
        QDialog::done(r);
    }
    /* While a control waits for its key, every key is the answer. */
    bool eventFilter(QObject *obj, QEvent *e) override
    {
        if (m_armed >= 0 && e->type() == QEvent::KeyPress && (obj == m_controls || obj == m_controls->viewport())) {
            keyForControl(static_cast<QKeyEvent *>(e));
            return true;
        }
        return QDialog::eventFilter(obj, e);
    }

private:
    QWidget *machinePage();
    QWidget *displayPage();
    QWidget *inputPage();
    QWidget *fujinetPage();
    void syncMachineRows();
    void rebuildPads();
    void fillControls();
    void arm(int target);
    void disarm(const QString &hint);
    void keyForControl(QKeyEvent *e);
    void pollPad();
    QCheckBox *machineCheck(const QString &text, const QString &tip, const char *key);

    osisession *m_s;
    RestartState m_start;

    QComboBox *m_machine = nullptr;
    QCheckBox *m_has630 = nullptr, *m_dac = nullptr, *m_card = nullptr;
    std::vector<QWidget *> m_cardRows;
    QFormLayout *m_padForm = nullptr;
    std::vector<QWidget *> m_padRows;
    unsigned m_padGen = 0;
    QCheckBox *m_external = nullptr;
    QLineEdit *m_addr = nullptr;
    QTableWidget *m_controls = nullptr;
    std::vector<int> m_rowTarget;      /* the target of each table row */
    QLabel *m_hint = nullptr;
    QTimer m_padTimer;
    int m_armed = -1;                  /* the target waiting for a key or pad button */
};

PrefsDialog::PrefsDialog(QWidget *parent, osisession *session)
    : QDialog(parent), m_s(session), m_start(restartState(session))
{
    setWindowTitle(QStringLiteral("Preferences"));
    resize(700, 800);
    auto *outer = new QVBoxLayout(this);
    auto *tabs = new QTabWidget;
    tabs->addTab(scrolled(machinePage()), QStringLiteral("Machine"));
    tabs->addTab(scrolled(displayPage()), QStringLiteral("Display && Audio"));
    tabs->addTab(scrolled(inputPage()), QStringLiteral("Input"));
    tabs->addTab(scrolled(fujinetPage()), QStringLiteral("FujiNet"));
    outer->addWidget(tabs, 1);
    outer->addWidget(note(QStringLiteral("The picture, the volume and the controls apply as you change them; the "
                                         "machine, display area, audio, gamepad and FujiNet options take effect by "
                                         "power-cycling the Challenger when this window closes.")));

    /* Help, F1 and Ctrl+Shift+H (the app's shortcuts don't reach a modal
     * dialog) open the page's own */
    auto helpContext = [this, tabs] {
        setProperty("osiHelpContext", QString::fromLatin1(kPageContext[tabs->currentIndex()]));
    };
    helpContext();
    connect(tabs, &QTabWidget::currentChanged, this, helpContext);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close | QDialogButtonBox::Help);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::helpRequested, this, [this] { osiHelpFor(this); });
    for (const char *key : { "F1", "Ctrl+Shift+H" })
        new QShortcut(QKeySequence(QString::fromLatin1(key)), this, [this] { osiHelpFor(this); });
    outer->addWidget(buttons);

    syncMachineRows();
    connect(&m_padTimer, &QTimer::timeout, this, [this] { pollPad(); });
}

/* ---- Machine --------------------------------------------------------------- */

/* A checkbox bound to a settings key, read through the session's defaults. */
QCheckBox *PrefsDialog::machineCheck(const QString &text, const QString &tip, const char *key)
{
    osisession_start_opts o;
    osisession_default_opts(m_s, &o);
    int v = 0;
    if (!strcmp(key, "cpu_fast")) v = o.cpu_fast;
    else if (!strcmp(key, "basic_fixed")) v = o.basic_fixed;
    else if (!strcmp(key, "has630")) v = o.has630;
    else if (!strcmp(key, "series1_dac")) v = o.series1_dac;
    else if (!strcmp(key, "card")) v = o.card;
    else if (!strcmp(key, "card_ram")) v = o.card_ram;
    else if (!strcmp(key, "card_floppy")) v = o.card_floppy;
    else if (!strcmp(key, "boot_fujinet")) v = o.boot_fujinet;
    auto *b = new QCheckBox(text);
    b->setToolTip(tip);
    b->setChecked(v != 0);
    const std::string k = key;
    connect(b, &QCheckBox::toggled, this, [this, k](bool on) {
        osisession_set_int(m_s, k.c_str(), on ? 1 : 0);
        syncMachineRows();
    });
    return b;
}

QWidget *PrefsDialog::machinePage()
{
    osisession_start_opts o;
    osisession_default_opts(m_s, &o);
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);

    m_machine = new QComboBox;
    for (int i = 0; i < OSI_MACHINE_COUNT; ++i)
        m_machine->addItem(local(osi_machine_name(i)));
    m_machine->setCurrentIndex(o.machine >= 0 && o.machine < OSI_MACHINE_COUNT ? o.machine : 0);
    connect(m_machine, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (idx < 0) return;
        osisession_set_int(m_s, "machine", idx);
        syncMachineRows();
    });
    form->addRow(QStringLiteral("Machine"), m_machine);

    auto *ram = new QComboBox;
    ram->addItems({ QStringLiteral("4 KB"), QStringLiteral("8 KB") });
    ram->setCurrentIndex(o.ram_kb >= 8 ? 1 : 0);
    ram->setToolTip(QStringLiteral("The 600 board's own RAM, from $0000"));
    connect(ram, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (idx >= 0) osisession_set_int(m_s, "ram_kb", idx ? 8 : 4);
    });
    form->addRow(QStringLiteral("RAM"), ram);

    form->addRow(machineCheck(QStringLiteral("1.97 MHz speed-up"),
                              QStringLiteral("Run the 6502 at 1.966 MHz instead of 0.983"), "cpu_fast"));
    form->addRow(machineCheck(QStringLiteral("BASIC with the garbage-collection fix"),
                              QStringLiteral("The fixed $B000 BASIC ROM"), "basic_fixed"));
    m_has630 = machineCheck(QStringLiteral("Model 630 colour/I/O expander"),
                            QStringLiteral("Colour and the tone generator (Series II only)"), "has630");
    form->addRow(m_has630);
    m_dac = machineCheck(QStringLiteral("Series I sound on the keyboard port"),
                         QStringLiteral("The 600 rev B's 4-bit DAC (Series I only)"), "series1_dac");
    form->addRow(m_dac);

    m_card = machineCheck(QStringLiteral("FujiNet card on J1"),
                          QStringLiteral("The FujiNet card, with its RAM, floppy controller and the pipe to FujiNet"),
                          "card");
    form->addRow(m_card);
    for (QWidget *w : { machineCheck(QStringLiteral("Card RAM, 24K"), QStringLiteral("The card's DIP switch for its 24K RAM at $2000-$7FFF"), "card_ram"),
                        machineCheck(QStringLiteral("Card floppy, drives A and B"), QStringLiteral("The card's DIP switch for the Model 610 floppy controller"), "card_floppy"),
                        machineCheck(QStringLiteral("Boot FujiNet at power-on (answer D)"), QStringLiteral("Type D at the D/C/W/M? prompt for you"), "boot_fujinet") }) {
        form->addRow(w);
        m_cardRows.push_back(w);
    }

    /* the built-in ROMs, read-only */
    auto *roms = new QTableWidget(osisession_rom_item_count(), 4);
    roms->setHorizontalHeaderLabels({ QStringLiteral("ROM"), QStringLiteral("File"), QStringLiteral("Where"),
                                      QStringLiteral("CRC-32") });
    roms->verticalHeader()->setVisible(false);
    roms->setEditTriggers(QAbstractItemView::NoEditTriggers);
    roms->setSelectionMode(QAbstractItemView::NoSelection);
    roms->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    roms->horizontalHeader()->setStretchLastSection(true);
    roms->setMinimumHeight(180);
    for (int i = 0; i < osisession_rom_item_count(); ++i) {
        const osi_rom_item *item = osisession_rom_item(i);
        if (!item) continue;
        roms->setItem(i, 0, new QTableWidgetItem(local(item->name)));
        roms->setItem(i, 1, new QTableWidgetItem(local(item->file)));
        roms->setItem(i, 2, new QTableWidgetItem(local(item->where)));
        roms->setItem(i, 3, new QTableWidgetItem(QStringLiteral("%1").arg(item->crc, 8, 16, QLatin1Char('0')).toUpper()));
    }
    auto *group = new QGroupBox(QStringLiteral("Built-in ROMs"));
    auto *gv = new QVBoxLayout(group);
    gv->addWidget(note(QStringLiteral("The Challenger's ROMs are part of the app (see COMPLIANCE.md); nothing to import.")));
    gv->addWidget(roms);
    form->addRow(group);
    return page;
}

/* The rows that only apply to one machine or to the card. */
void PrefsDialog::syncMachineRows()
{
    const bool s2 = m_machine->currentIndex() == OSI_MACHINE_C1P_SERIES2;
    m_has630->setEnabled(s2);
    m_dac->setEnabled(!s2);
    for (QWidget *w : m_cardRows) w->setEnabled(m_card->isChecked());
}

/* ---- Display & Audio ---------------------------------------------------------- */

QWidget *PrefsDialog::displayPage()
{
    osisession_start_opts o;
    osisession_default_opts(m_s, &o);
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);

    auto *area = new QComboBox;
    for (int i = 0; i < OSI_AREA_COUNT; ++i) area->addItem(local(osi_area_name(i)));
    area->setCurrentIndex(o.area >= 0 && o.area < OSI_AREA_COUNT ? o.area : 0);
    area->setToolTip(QStringLiteral("What part of the 600's raster shows (applied at the power cycle)"));
    connect(area, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (idx >= 0) osisession_set_int(m_s, "display_area", idx);
    });
    form->addRow(QStringLiteral("Display area"), area);

    auto *phos = new QComboBox;
    for (int i = 0; i < OSI_PHOSPHOR_COUNT; ++i) phos->addItem(local(osi_phosphor_name(i)));
    phos->setCurrentIndex(o.phosphor >= 0 && o.phosphor < OSI_PHOSPHOR_COUNT ? o.phosphor : 0);
    phos->setToolTip(QStringLiteral("The monochrome tube, used when the 630's colour is off"));
    connect(phos, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (idx >= 0) osisession_set_int(m_s, "phosphor", idx);
    });
    form->addRow(QStringLiteral("Phosphor"), phos);

    /* "aspect" is 0 for the TV's shape (the default), 1 for square dots */
    auto *aspect = new QComboBox;
    aspect->addItems({ QStringLiteral("TV shape"), QStringLiteral("Square dots") });
    aspect->setCurrentIndex(osisession_get_int(m_s, "aspect", 0) == 0 ? 0 : 1);
    connect(aspect, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (idx >= 0) osisession_set_int(m_s, "aspect", idx);
    });
    form->addRow(QStringLiteral("Aspect"), aspect);
    auto *smooth = check(QStringLiteral("Smooth scaling"),
                         QStringLiteral("Blend the pixels when the picture is stretched; off keeps them sharp"),
                         m_s, "smooth", 0);
    connect(smooth, &QCheckBox::toggled, this, [this](bool on) { osisession_set_int(m_s, "smooth", on ? 1 : 0); });
    form->addRow(smooth);

    auto *snd = check(QStringLiteral("Enable audio"), QStringLiteral("Open the system audio device"),
                      m_s, "enable_audio", 1);
    connect(snd, &QCheckBox::toggled, this, [this](bool on) { osisession_set_int(m_s, "enable_audio", on ? 1 : 0); });
    form->addRow(snd);
    auto *volume = new QSlider(Qt::Horizontal);
    volume->setRange(0, 100);
    volume->setValue(osisession_get_int(m_s, "volume", 100));
    auto *percent = new QLabel(QStringLiteral("%1%").arg(volume->value()));
    percent->setMinimumWidth(percent->fontMetrics().horizontalAdvance(QStringLiteral("100%")));
    connect(volume, &QSlider::valueChanged, this, [this, percent](int v) {
        osisession_set_volume(m_s, v);
        percent->setText(QStringLiteral("%1%").arg(v));
    });
    auto *row = new QHBoxLayout;
    row->addWidget(volume, 1);
    row->addWidget(percent);
    form->addRow(QStringLiteral("Volume"), row);
    return page;
}

/* ---- Input ----------------------------------------------------------------------- */

QWidget *PrefsDialog::inputPage()
{
    auto *page = new QWidget;
    auto *v = new QVBoxLayout(page);
    auto *top = new QFormLayout;
    auto *mode = new QComboBox;
    mode->addItems({ QStringLiteral("Typing (characters)"), QStringLiteral("Positional (keys by position)") });
    mode->setCurrentIndex(osisession_key_mode(m_s) == OSI_KEYMODE_POSITIONAL ? 1 : 0);
    mode->setToolTip(QStringLiteral("Typing: what you type is what the C1P gets. Positional: keys by place on "
                                    "the matrix, held while the host key is, for games."));
    connect(mode, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (idx < 0) return;
        osisession_set_key_mode(m_s, idx);
        osisession_set_int(m_s, "key_mode", idx);
    });
    top->addRow(QStringLiteral("Keyboard"), mode);
    auto *gp = check(QStringLiteral("Enable gamepads"), QStringLiteral("Poll USB and Bluetooth gamepads"),
                     m_s, "enable_gamepad", 1);
    connect(gp, &QCheckBox::toggled, this, [this](bool on) { osisession_set_int(m_s, "enable_gamepad", on ? 1 : 0); });
    top->addRow(gp);
    v->addLayout(top);

    /* one row per pad, refreshed as they come and go */
    auto *pads = new QGroupBox(QStringLiteral("Gamepads"));
    auto *pv = new QVBoxLayout(pads);
    pv->addWidget(note(QStringLiteral("The first pad is Joystick 1, the next Joystick 2, unless chosen here.")));
    m_padForm = new QFormLayout;
    pv->addLayout(m_padForm);
    v->addWidget(pads);
    m_padGen = osisession_gamepad_generation(m_s);
    rebuildPads();
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] {
        const unsigned gen = osisession_gamepad_generation(m_s);
        if (gen == m_padGen) return;
        m_padGen = gen;
        rebuildPads();
    });
    timer->start(1000);

    /* every control with its key and gamepad button: choose one, then press */
    auto *controls = new QGroupBox(QStringLiteral("Controls"));
    auto *cv = new QVBoxLayout(controls);
    for (int t = 0; t < OSI_TARGET_COUNT; ++t)
        if (osi_target_valid(t)) m_rowTarget.push_back(t);
    m_controls = new QTableWidget((int)m_rowTarget.size(), 3);
    m_controls->setHorizontalHeaderLabels({ QStringLiteral("Control"), QStringLiteral("Key"), QStringLiteral("Gamepad") });
    m_controls->verticalHeader()->setVisible(false);
    m_controls->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_controls->setSelectionMode(QAbstractItemView::SingleSelection);
    m_controls->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_controls->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_controls->setMinimumHeight(240);
    m_controls->installEventFilter(this);
    m_controls->viewport()->installEventFilter(this);
    fillControls();
    connect(m_controls, &QTableWidget::cellClicked, this, [this](int row, int) { arm(m_rowTarget[row]); });
    cv->addWidget(m_controls);
    m_hint = note(QStringLiteral("Choose a control, then press the key or the gamepad button to give it. "
                                 "A key does one thing: it is taken from its old job. Keys bind in Positional mode; "
                                 "BREAK, the joysticks and the system actions bind in both."));
    cv->addWidget(m_hint);
    auto *row = new QHBoxLayout;
    auto *clear = new QPushButton(QStringLiteral("Clear"));
    clear->setToolTip(QStringLiteral("Take the key and the gamepad button off the chosen control"));
    connect(clear, &QPushButton::clicked, this, [this] {
        const int r = m_controls->currentRow();
        if (r < 0 || r >= (int)m_rowTarget.size()) return;
        const int t = m_rowTarget[r];
        osisession_binding_set_key(m_s, t, 0, nullptr, 0);
        osisession_binding_set_button(m_s, t, OSI_PAD_BTN_NONE, nullptr, 0);
        disarm(QStringLiteral("%1 has no key or button now.").arg(local(osi_target_name(t))));
        fillControls();
    });
    auto *reset = new QPushButton(QStringLiteral("Defaults"));
    connect(reset, &QPushButton::clicked, this, [this] {
        osisession_bindings_reset(m_s);
        disarm(QStringLiteral("Every control is back to its default."));
        fillControls();
    });
    row->addWidget(clear);
    row->addWidget(reset);
    row->addStretch(1);
    cv->addLayout(row);
    v->addWidget(controls, 1);
    return page;
}

void PrefsDialog::fillControls()
{
    const int sel = m_controls->currentRow();
    for (int r = 0; r < (int)m_rowTarget.size(); ++r) {
        const int t = m_rowTarget[r];
        const osi_binding b = osisession_binding_get(m_s, t);
        char key[48] = "";
        if (b.keysym) osisession_keysym_name(b.keysym, key, sizeof key);
        const QString texts[3] = { local(osi_target_name(t)), key[0] ? local(key) : QStringLiteral("—"),
                                   b.button != OSI_PAD_BTN_NONE ? local(osi_pad_button_name(b.button))
                                                                : QStringLiteral("—") };
        for (int c = 0; c < 3; ++c) {
            QTableWidgetItem *it = m_controls->item(r, c);
            if (!it) {
                it = new QTableWidgetItem;
                m_controls->setItem(r, c, it);
            }
            it->setText(texts[c]);
        }
    }
    if (sel >= 0) m_controls->selectRow(sel);
}

void PrefsDialog::arm(int target)
{
    m_armed = target;
    osisession_gamepad_capture_begin(m_s);
    m_padTimer.start(50);
    m_hint->setText(QStringLiteral("Press a key or a gamepad button for %1 (Escape cancels).")
                        .arg(local(osi_target_name(target))));
}

void PrefsDialog::disarm(const QString &hint)
{
    m_armed = -1;
    m_padTimer.stop();
    osisession_gamepad_capture_cancel(m_s);
    m_hint->setText(hint);
}

void PrefsDialog::keyForControl(QKeyEvent *e)
{
    if (e->isAutoRepeat() || e->key() == Qt::Key_Shift || e->key() == Qt::Key_Alt || e->key() == Qt::Key_Meta)
        return;
    if (e->key() == Qt::Key_Escape) {
        disarm(QStringLiteral("Cancelled."));
        return;
    }
    const uint32_t ks = osiKeysymFromQt(e);
    if (!ks) return;
    if (osiIsAppKey(e)) {
        m_hint->setText(QStringLiteral("F9, F11 and F12 are the app's and cannot be given to a control."));
        return;
    }
    char stolen[128] = "", name[48] = "";
    const int target = m_armed;
    osisession_binding_set_key(m_s, target, ks, stolen, sizeof stolen);
    osisession_keysym_name(ks, name, sizeof name);
    disarm(stolen[0] ? QStringLiteral("%1 is now %2 (taken from %3).").arg(local(osi_target_name(target)), local(name), local(stolen))
                     : QStringLiteral("%1 is now %2.").arg(local(osi_target_name(target)), local(name)));
    fillControls();
}

void PrefsDialog::pollPad()
{
    int button;
    if (m_armed < 0) { m_padTimer.stop(); return; }
    if (!osisession_gamepad_capture_poll(m_s, &button)) return;
    char stolen[128] = "";
    const int target = m_armed;
    osisession_binding_set_button(m_s, target, button, stolen, sizeof stolen);
    disarm(stolen[0] ? QStringLiteral("%1 is now %2 (taken from %3).")
                           .arg(local(osi_target_name(target)), local(osi_pad_button_name(button)), local(stolen))
                     : QStringLiteral("%1 is now %2.").arg(local(osi_target_name(target)), local(osi_pad_button_name(button))));
    fillControls();
}

void PrefsDialog::rebuildPads()
{
    for (QWidget *w : m_padRows) m_padForm->removeRow(w);
    m_padRows.clear();
    const int n = osisession_gamepad_count(m_s);
    if (n == 0) {
        auto *l = note(QStringLiteral("No gamepads connected: plug one in and it is picked up as it appears."));
        m_padForm->addRow(l);
        m_padRows.push_back(l);
        return;
    }
    for (int i = 0; i < n && i < 8; ++i) {
        char name[128];
        osisession_gamepad_name(m_s, i, name, sizeof name);
        auto *box = new QComboBox;
        box->addItems({ QStringLiteral("Automatic"), QStringLiteral("Joystick 1"), QStringLiteral("Joystick 2") });
        const int assign = osisession_gamepad_assignment(m_s, i);
        box->setCurrentIndex(assign < 0 || assign > 1 ? 0 : assign + 1);
        const int eff = osisession_gamepad_effective_port(m_s, i);
        box->setToolTip(eff >= 0 ? QStringLiteral("Driving joystick %1").arg(eff + 1) : QStringLiteral("Driving no joystick"));
        connect(box, &QComboBox::currentIndexChanged, box, [this, i](int idx) {
            osisession_gamepad_assign(m_s, i, idx - 1);
        });
        m_padForm->addRow(local(name), box);
        m_padRows.push_back(box);
    }
}

/* ---- FujiNet ---------------------------------------------------------------- */

QWidget *PrefsDialog::fujinetPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    auto *fuji = check(QStringLiteral("Enable FujiNet"),
                       QStringLiteral("Run the in-process FujiNet the card dials into. Off means no "
                                      "network and a link-down card."), m_s, "enable_fujinet", 1);
    connect(fuji, &QCheckBox::toggled, this, [this](bool on) { osisession_set_int(m_s, "enable_fujinet", on ? 1 : 0); });
    form->addRow(fuji);

    m_external = check(QStringLiteral("Use external FujiNet"),
                       QStringLiteral("Skip the built-in FujiNet and dial another instance at this address. "
                                      "Start that instance listening on the same port."),
                       m_s, "fujinet_external", 0);
    connect(m_external, &QCheckBox::toggled, this, [this](bool on) {
        osisession_set_int(m_s, "fujinet_external", on ? 1 : 0);
        m_addr->setEnabled(on);
    });
    form->addRow(m_external);

    m_addr = new QLineEdit(local(osisession_get_str(m_s, "fujinet_external_addr", "")));
    m_addr->setPlaceholderText(QStringLiteral("127.0.0.1:%1").arg(OSISESSION_BOIP_PORT));
    m_addr->setEnabled(m_external->isChecked());
    /* valid text (or none, meaning the default) is saved; anything else is
     * shown in red and not saved */
    connect(m_addr, &QLineEdit::textChanged, this, [this](const QString &text) {
        char host[64];
        int port;
        const QByteArray addr = text.trimmed().toUtf8();
        if (osisession_parse_hostport(addr.constData(), host, sizeof host, &port) != 0) {
            m_addr->setStyleSheet(QStringLiteral("QLineEdit { color: #d83b3b; }"));
            return;
        }
        m_addr->setStyleSheet(QString());
        osisession_set_str(m_s, "fujinet_external_addr", addr.constData());
    });
    form->addRow(QStringLiteral("Address"), m_addr);
    form->addRow(note(QStringLiteral("host:port, or just a port; empty means 127.0.0.1:%1. The card dials "
                                     "this BoIP address, as it does the built-in FujiNet's.")
                          .arg(OSISESSION_BOIP_PORT)));

    const bool external = osisession_fujinet_external(m_s) != 0;
    const QString url = local(osisession_fujinet_webui_url(m_s));
    auto *web = new QLabel(external ? QStringLiteral("FujiNet is external") : url.toHtmlEscaped());
    web->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *open = new QPushButton(QStringLiteral("Open"));
    open->setToolTip(QStringLiteral("Open FujiNet's web UI in the browser"));
    open->setEnabled(!external && osisession_fujinet_running(m_s));
    connect(open, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
    auto *row = new QHBoxLayout;
    row->addWidget(web, 1);
    row->addWidget(open);
    form->addRow(QStringLiteral("Web UI"), row);
    return page;
}


} // namespace

/* ---- the public entry point ------------------------------------------------- */

bool SettingsDialog::run(QWidget *parent, osisession *session)
{
    PrefsDialog dlg(parent, session);
    dlg.exec();
    return dlg.restartNeeded();
}
