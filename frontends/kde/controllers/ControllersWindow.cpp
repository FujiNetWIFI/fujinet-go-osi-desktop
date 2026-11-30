/*
 * ControllersWindow -- see ControllersWindow.h.
 *
 * The Challenger 1P's keyboard as the user's photo of it shows: black keys with
 * white legends on the putty deck under the aluminium CHALLENGER 1P nameplate,
 * the SHIFT LOCK lamp, and the two joysticks below. Everything is painted from
 * the session's layout (osisession_controls_layout, in units of one key pitch)
 * and hit-tested with osisession_controls_hit, so every frontend shows the same
 * parts in the same places.
 *
 * A press on a key (or an arrow, FIRE, BREAK) holds it while the mouse is down
 * (osisession_pointer_press); SHIFT LOCK toggles on the press. A drag from a
 * stick's middle holds the direction it points
 * (osisession_stick_from_vector, eight ways). Dragging off a key lets it go.
 * What the machine sees held -- host keyboard, gamepads and this window -- is
 * filled in the accent, so the window doubles as an input tester. Keys typed
 * with it active go to the Challenger as in the main window.
 *
 * FIXED SIZE: the drawing is a fixed number of pixels per layout unit, Map
 * legends are fitted into their parts, and gamepad names are elided, so
 * neither Map mode nor a long name resizes the window. A singleton, hidden
 * rather than destroyed, so a half-done remap survives closing it. A timer
 * runs only while it is visible.
 *
 * MAP MODE: Map arms a two-step rebind -- click a part (a key, an arrow, FIRE,
 * BREAK, or one of the app's actions along the bottom), then press a host key
 * or a gamepad button. Rebinding steals the key from whatever held it (named in
 * the hint). Escape cancels; while Map is armed nothing is typed into the
 * Challenger. "Show bindings" draws each part's key and button in place of its
 * legend.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ControllersWindow.h"

#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPolygonF>
#include <QPushButton>
#include <QRadialGradient>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>

#include <functional>
#include <utility>
#include <vector>

#include "../FujiNetWindows.h"
#include "../KeyForward.h"
#include "../debugger/DebuggerWindow.h"
#include "../help/HelpWindow.h"

namespace {

constexpr qreal kUnit = 40.0;        /* pixels per layout unit (one key pitch) */
constexpr int kPadX = 16;            /* the margin round the layout */
constexpr int kTop = 12;             /* where the layout's origin sits */
constexpr int kBottom = 44;          /* room for the app's actions in Map mode */
constexpr int kMaxPadRows = 3;

QColor rgb(unsigned v) { return QColor((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff); }

const QColor kInk(0xD8, 0xD4, 0xCC);       /* light text on a dark part */
const QColor kPlate(0x3B, 0x3A, 0x39);     /* an app action's resting face */
const QColor kPlateEdge(0x1A, 0x19, 0x19);

QString local(const char *s) { return QString::fromUtf8(s ? s : ""); }

QFont scaledFont(QFont f, qreal scale, bool bold = false)
{
    f.setPointSizeF((f.pointSizeF() > 0 ? f.pointSizeF() : 10) * scale);
    f.setBold(bold);
    return f;
}

/* Lines centred in r, the font shrunk until they fit. */
void drawFitted(QPainter &p, const QRectF &r, const QString &text, QFont f)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (;;) {
        const QFontMetricsF fm(f);
        qreal w = 0;
        for (const QString &l : lines) w = qMax(w, fm.horizontalAdvance(l));
        if ((w <= r.width() && fm.lineSpacing() * lines.size() <= r.height() + 2) || f.pointSizeF() <= 5.0)
            break;
        f.setPointSizeF(f.pointSizeF() - 0.5);
    }
    p.setFont(f);
    p.drawText(r, Qt::AlignCenter, text);
}

QString keyName(osisession *s, int target)
{
    const osi_binding b = osisession_binding_get(s, target);
    char key[48] = "";
    if (b.keysym) osisession_keysym_name(b.keysym, key, sizeof key);
    return local(key);
}

/* A part's binding as Map mode shows it: the key over the gamepad button. */
QString bindingText(osisession *s, int target)
{
    const osi_binding b = osisession_binding_get(s, target);
    const QString key = keyName(s, target);
    QString text = key.isEmpty() ? QStringLiteral("—") : key;
    if (b.button != OSI_PAD_BTN_NONE) text += QLatin1Char('\n') + local(osi_pad_button_name(b.button));
    return text;
}

QString bindingTip(osisession *s, int target)
{
    const osi_binding b = osisession_binding_get(s, target);
    const QString key = keyName(s, target);
    QString tip = QStringLiteral("%1: %2").arg(local(osi_target_name(target)),
                                               key.isEmpty() ? QStringLiteral("no key") : key);
    if (b.button != OSI_PAD_BTN_NONE) tip += QStringLiteral(", ") + local(osi_pad_button_name(b.button));
    return tip;
}

/* ---- ElidedLabel ------------------------------------------------------------ */

/* A label that never widens the window: one line elides, more wrap into a
 * fixed height. */
class ElidedLabel : public QWidget {
public:
    explicit ElidedLabel(bool dim, int lines = 1) : m_dim(dim), m_lines(lines)
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    }
    void setText(const QString &text)
    {
        if (text == m_text) return;
        m_text = text;
        update();
    }
    QSize sizeHint() const override { return QSize(0, fontMetrics().lineSpacing() * m_lines); }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setPen(m_dim ? QColor(Qt::gray) : palette().color(QPalette::WindowText));
        if (m_lines > 1)
            p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, m_text);
        else
            p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(m_text, Qt::ElideRight, width()));
    }

private:
    QString m_text;
    bool m_dim;
    int m_lines;
};

/* ---- SkinWidget: the C1P's keyboard and its two joysticks ------------------------------ */

class SkinWidget : public QWidget {
public:
    /* onPick: a part was chosen in Map mode (its target); onHint: a message for the hint line */
    SkinWidget(osisession *session, std::function<void(int)> onPick, std::function<void(const QString &)> onHint)
        : m_session(session), m_onPick(std::move(onPick)), m_onHint(std::move(onHint))
    {
        setFocusPolicy(Qt::NoFocus);
        setMouseTracking(false);
        load();
    }

    /* Lets go of everything the mouse holds (also on focus loss and rebuild). */
    void releaseAll()
    {
        if (m_hold == Stick && m_dragPort >= 0) osisession_pointer_joy(m_session, m_dragPort, 0);
        if (m_holdTarget >= 0) osisession_press_pointer(m_holdTarget, false);
        m_holdTarget = -1;
        m_holdIdx = -1;
        m_dragPort = -1;
        m_stickMask = 0;
        m_hold = None;
        update();
    }

    /* -2 idle, -1 armed, >= 0 waiting for a key or pad button for that target */
    void setMap(int state)
    {
        m_map = state;
        update();
    }
    void setShowBindings(bool on)
    {
        m_showBindings = on;
        update();
    }

    /* What the machine sees held (keyboard, gamepads, the mouse); repaints
     * only on a change. */
    void pollHeld()
    {
        bool changed = false;
        for (int i = 0; i < m_n; ++i) {
            const osi_control &c = m_layout[i];
            const char on = c.target >= 0 && osisession_target_held(m_session, c.target) != 0;
            if (on != m_lit[i]) {
                m_lit[i] = on;
                changed = true;
            }
        }
        if (changed) update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        for (int i = 0; i < m_n; ++i) {
            const osi_control &c = m_layout[i];
            switch (c.kind) {
            case OSI_CTL_DECK: paintDeck(p, rectOf(i)); break;
            case OSI_CTL_PLATE: paintPlate(p, rectOf(i), local(c.label)); break;
            case OSI_CTL_CAPTION:
                p.setPen(palette().color(QPalette::WindowText));
                p.setFont(scaledFont(font(), 0.95, true));
                p.drawText(rectOf(i), Qt::AlignLeft | Qt::AlignVCenter, local(c.label));
                break;
            case OSI_CTL_STICK: paintStick(p, rectOf(i)); break;
            case OSI_CTL_KEY:
            case OSI_CTL_LATCH:
            case OSI_CTL_BREAK: paintKey(p, i); break;
            case OSI_CTL_JOY_DIR: paintArrow(p, i); break;
            case OSI_CTL_JOY_FIRE: paintFire(p, i); break;
            default: break;
            }
        }
        paintActions(p);
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() != Qt::LeftButton) return;
        const QPointF pos = e->position();
        if (m_map != -2) {
            pick(pos);
            return;
        }
        if (m_hold != None) return;          /* one thing at a time */
        const int idx = hitAt(pos);
        if (idx < 0) return;
        const osi_control &c = m_layout[idx];
        if (c.kind == OSI_CTL_STICK) {
            m_hold = Stick;
            m_dragPort = c.port;
            m_stickIdx = idx;
            setStick(pos);
        } else if (c.target >= 0) {
            m_hold = Part;
            m_holdIdx = idx;
            m_holdTarget = c.target;
            osisession_pointer_press(m_session, c.target, 1);
        }
        update();
    }

    /* Dragging off a key lets it go (and back on, holds it again); on the
     * stick it moves from one direction to the next. */
    void mouseMoveEvent(QMouseEvent *e) override
    {
        const QPointF pos = e->position();
        if (m_hold == Stick) {
            setStick(pos);
        } else if (m_hold == Part) {
            const bool on = hitAt(pos) == m_holdIdx;
            const osi_control &c = m_layout[m_holdIdx];
            if (on && m_holdTarget < 0) {
                m_holdTarget = c.target;
                osisession_pointer_press(m_session, c.target, 1);
            } else if (!on && m_holdTarget >= 0) {
                osisession_pointer_press(m_session, m_holdTarget, 0);
                m_holdTarget = -1;
            }
        }
    }

    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() != Qt::LeftButton) return;
        if (m_hold != None) releaseAll();
    }

    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::ToolTip) {
            auto *he = static_cast<QHelpEvent *>(e);
            const QString tip = tipAt(he->pos());
            if (tip.isEmpty())
                QToolTip::hideText();
            else
                QToolTip::showText(he->globalPos(), tip, this);
            return true;
        }
        return QWidget::event(e);
    }

private:
    enum Hold { None, Part, Stick };

    void osisession_press_pointer(int target, bool down) { osisession_pointer_press(m_session, target, down ? 1 : 0); }

    void load()
    {
        float w = 0, h = 0;
        m_layout = osisession_controls_layout(osisession_get_int(m_session, "machine", OSI_MACHINE_C1P_SERIES2),
                                              &m_n, &w, &h);
        m_lit.assign((size_t)m_n, 0);
        setFixedSize(qCeil(w * kUnit) + 2 * kPadX, kTop + qCeil(h * kUnit) + kBottom);
    }

    int machine() const { return osisession_get_int(m_session, "machine", OSI_MACHINE_C1P_SERIES2); }

    QRectF rectOf(int i) const
    {
        const osi_control &c = m_layout[i];
        return QRectF(kPadX + c.x * kUnit, kTop + c.y * kUnit, c.w * kUnit, c.h * kUnit);
    }

    int hitAt(const QPointF &pos) const
    {
        return osisession_controls_hit(machine(), float((pos.x() - kPadX) / kUnit), float((pos.y() - kTop) / kUnit));
    }

    /* A drag on the stick: the directions its vector from the middle holds. */
    void setStick(const QPointF &pos)
    {
        const QRectF r = rectOf(m_stickIdx);
        const QPointF d = pos - r.center();
        const unsigned mask = osisession_stick_from_vector(float(d.x()), float(d.y()), float(r.width() / 2));
        if (mask == m_stickMask) return;
        m_stickMask = mask;
        osisession_pointer_joy(m_session, m_dragPort, mask);
        update();
    }

    /* Map mode: a click on a part picks its target. */
    void pick(const QPointF &pos)
    {
        for (int sa = 0; sa < OSI_SYSACT_COUNT; ++sa)
            if (actionRect(sa).contains(pos)) {
                m_onPick(OSI_TARGET_SYSACT(sa));
                return;
            }
        const int idx = hitAt(pos);
        if (idx < 0) return;
        const osi_control &c = m_layout[idx];
        if (c.target >= 0)
            m_onPick(c.target);
        else if (c.kind == OSI_CTL_STICK)
            m_onHint(QStringLiteral("Map the four arrows and FIRE: a diagonal holds two of them."));
    }

    QString tipAt(const QPoint &pos) const
    {
        for (int sa = 0; sa < OSI_SYSACT_COUNT; ++sa)
            if (showActions() && actionRect(sa).contains(pos)) return bindingTip(m_session, OSI_TARGET_SYSACT(sa));
        const int idx = hitAt(pos);
        if (idx < 0) return QString();
        const osi_control &c = m_layout[idx];
        if (c.target >= 0) return bindingTip(m_session, c.target);
        if (c.kind == OSI_CTL_STICK) return QStringLiteral("Drag from the middle to tilt: eight directions");
        return QString();
    }

    bool mapping() const { return m_map != -2; }
    bool showBind() const { return mapping() || m_showBindings; }
    bool showActions() const { return showBind(); }

    /* the app's own actions, along the bottom (Map mode and "show bindings") */
    QRectF actionRect(int sa) const
    {
        const qreal w = 190, h = 28, gap = 14;
        const qreal total = OSI_SYSACT_COUNT * w + (OSI_SYSACT_COUNT - 1) * gap;
        return QRectF((width() - total) / 2 + sa * (w + gap), height() - kBottom + 8, w, h);
    }

    /* held now, or the part Map is waiting for a binding for */
    bool lit(int i) const
    {
        const osi_control &c = m_layout[i];
        if (mapping()) return c.target >= 0 && c.target == m_map;
        return m_lit[(size_t)i] != 0;
    }

    /* ---- painting ---- */

    void paintDeck(QPainter &p, const QRectF &r)
    {
        QLinearGradient g(r.topLeft(), r.bottomLeft());
        g.setColorAt(0, rgb(OSI_SKIN_DECK_RGB));
        g.setColorAt(1, rgb(OSI_SKIN_DECK_DARK));
        p.setPen(QPen(rgb(OSI_SKIN_DECK_DARK).darker(130), 1.5));
        p.setBrush(g);
        p.drawRoundedRect(r.adjusted(0.75, 0.75, -0.75, -0.75), 12, 12);
    }

    void paintPlate(QPainter &p, const QRectF &r, const QString &text)
    {
        QLinearGradient g(r.topLeft(), r.bottomLeft());
        g.setColorAt(0, rgb(OSI_SKIN_PLATE_RGB).lighter(135));
        g.setColorAt(0.5, rgb(OSI_SKIN_PLATE_RGB));
        g.setColorAt(1, rgb(OSI_SKIN_PLATE_RGB).darker(125));
        p.setPen(QPen(rgb(OSI_SKIN_PLATE_RGB).darker(170), 1));
        p.setBrush(g);
        p.drawRoundedRect(r, 4, 4);
        QFont f = scaledFont(font(), 1.6, true);
        f.setWeight(QFont::Black);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 2.5);
        p.setPen(rgb(OSI_SKIN_PLATE_TEXT));
        drawFitted(p, r.adjusted(8, 0, -8, 0), text, f);
    }

    void paintStick(QPainter &p, const QRectF &r)
    {
        QRadialGradient g(r.center() - QPointF(r.width() * 0.12, r.height() * 0.15), r.width() * 0.7);
        g.setColorAt(0, QColor(0x3A, 0x39, 0x3F));
        g.setColorAt(1, rgb(OSI_SKIN_KEY_RGB));
        p.setPen(QPen(QColor(0x05, 0x05, 0x07), 1.5));
        p.setBrush(g);
        p.drawEllipse(r);
        /* the shaft, tilted toward what the mouse holds */
        QPointF shift;
        const unsigned m = m_hold == Stick ? m_stickMask : 0;
        if (m & (1u << OSI_JOY_LEFT)) shift.rx() -= 1;
        if (m & (1u << OSI_JOY_RIGHT)) shift.rx() += 1;
        if (m & (1u << OSI_JOY_UP)) shift.ry() -= 1;
        if (m & (1u << OSI_JOY_DOWN)) shift.ry() += 1;
        const qreal k = r.width() * 0.07;
        p.setPen(QPen(QColor(0x0A, 0x0A, 0x0C), 1));
        p.setBrush(QColor(0x58, 0x57, 0x5E));
        p.drawEllipse(r.center() + shift * k, r.width() * 0.09, r.width() * 0.09);
    }

    void paintKey(QPainter &p, int idx)
    {
        const osi_control &c = m_layout[idx];
        const bool held = lit(idx);
        const bool latched = c.kind == OSI_CTL_LATCH && osisession_shift_lock(m_session);
        QRectF r = rectOf(idx);
        if (held || latched) r.translate(0, 1.5);           /* pressed */
        const QColor body = held ? osiAccentColor() : rgb(OSI_SKIN_KEY_RGB);
        p.setPen(QPen(held ? osiAccentDarkColor() : QColor(0x03, 0x03, 0x05), 1.2));
        p.setBrush(body);
        p.drawRoundedRect(r, 5, 5);
        if (!held) {
            /* a subtle lighter top face */
            QLinearGradient g(r.topLeft(), r.bottomLeft());
            g.setColorAt(0, QColor(255, 255, 255, 46));
            g.setColorAt(1, QColor(255, 255, 255, 0));
            p.setPen(Qt::NoPen);
            p.setBrush(g);
            p.drawRoundedRect(r.adjusted(2.5, 2, -2.5, -r.height() * 0.45), 4, 4);
        }
        const QColor ink = held ? osiAccentInk() : rgb(OSI_SKIN_LEGEND_RGB);
        p.setPen(ink);
        if (showBind() && c.target >= 0) {
            drawFitted(p, r.adjusted(2, 1, -2, -1), bindingText(m_session, c.target), scaledFont(font(), 0.62, true));
        } else {
            const QString label = local(c.label).replace(QLatin1Char(' '), QLatin1Char('\n'));
            const QString legend = local(c.legend);
            if (!legend.isEmpty()) {
                /* the shifted legend small above, the key's own centred-low */
                drawFitted(p, QRectF(r.left() + 2, r.top() + 2, r.width() - 4, r.height() * 0.38), legend,
                           scaledFont(font(), 0.72, true));
                drawFitted(p, QRectF(r.left() + 2, r.top() + r.height() * 0.38, r.width() - 4, r.height() * 0.58),
                           label, scaledFont(font(), 1.05, true));
            } else {
                /* a lone character as big as a shifted key's own; words smaller */
                const qreal scale = label.size() == 1 ? 1.05 : label.contains(QLatin1Char('\n')) ? 0.62 : 0.8;
                drawFitted(p, r.adjusted(2, 2, -2, -2), label, scaledFont(font(), scale, true));
            }
        }
        if (c.kind == OSI_CTL_LATCH) {
            /* the SHIFT LOCK lamp */
            const QPointF lamp(r.right() - 7, r.top() + 7);
            p.setPen(QPen(QColor(0x20, 0x08, 0x06), 1));
            p.setBrush(latched ? QColor(0xFF, 0x4A, 0x32) : QColor(0x4A, 0x14, 0x10));
            p.drawEllipse(lamp, 3, 3);
            if (latched) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(0xFF, 0x7A, 0x60, 70));
                p.drawEllipse(lamp, 6, 6);
            }
        }
    }

    void paintArrow(QPainter &p, int idx)
    {
        const osi_control &c = m_layout[idx];
        const bool held = lit(idx);
        const QRectF r = rectOf(idx);
        p.setPen(QPen(held ? osiAccentDarkColor() : QColor(0x03, 0x03, 0x05), 1.2));
        p.setBrush(held ? osiAccentColor() : QColor(0x24, 0x23, 0x29));
        p.drawRoundedRect(r, 4, 4);
        const QPointF m = r.center();
        const qreal a = qMin(r.width(), r.height()) * 0.28;
        QPolygonF tri;
        if (c.act_mask & (1u << OSI_JOY_UP)) tri << QPointF(m.x(), m.y() - a) << QPointF(m.x() - a, m.y() + a * 0.8) << QPointF(m.x() + a, m.y() + a * 0.8);
        else if (c.act_mask & (1u << OSI_JOY_DOWN)) tri << QPointF(m.x(), m.y() + a) << QPointF(m.x() - a, m.y() - a * 0.8) << QPointF(m.x() + a, m.y() - a * 0.8);
        else if (c.act_mask & (1u << OSI_JOY_LEFT)) tri << QPointF(m.x() - a, m.y()) << QPointF(m.x() + a * 0.8, m.y() - a) << QPointF(m.x() + a * 0.8, m.y() + a);
        else tri << QPointF(m.x() + a, m.y()) << QPointF(m.x() - a * 0.8, m.y() - a) << QPointF(m.x() - a * 0.8, m.y() + a);
        if (showBind() && c.target >= 0) {
            /* the binding in place of the arrow */
            p.setPen(held ? osiAccentInk() : rgb(OSI_SKIN_LEGEND_RGB));
            drawFitted(p, r.adjusted(1, 1, -1, -1), bindingText(m_session, c.target), scaledFont(font(), 0.6, true));
        } else {
            p.setPen(Qt::NoPen);
            p.setBrush(held ? osiAccentInk() : rgb(OSI_SKIN_LEGEND_RGB));
            p.drawPolygon(tri);
        }
    }

    void paintFire(QPainter &p, int idx)
    {
        const osi_control &c = m_layout[idx];
        const bool held = lit(idx);
        const QRectF r = rectOf(idx);
        QRadialGradient g(r.center() - QPointF(r.width() * 0.15, r.height() * 0.2), r.width() * 0.7);
        g.setColorAt(0, held ? osiAccentColor().lighter(115) : QColor(0xEE, 0x4A, 0x40));
        g.setColorAt(1, held ? osiAccentColor() : QColor(0x9A, 0x12, 0x10));
        p.setPen(QPen(held ? osiAccentDarkColor() : QColor(0x4A, 0x08, 0x08), 1.5));
        p.setBrush(g);
        p.drawEllipse(r);
        p.setPen(held ? osiAccentInk() : QColor(Qt::white));
        if (showBind() && c.target >= 0)
            drawFitted(p, r.adjusted(r.width() * 0.15, r.height() * 0.15, -r.width() * 0.15, -r.height() * 0.15),
                       bindingText(m_session, c.target), scaledFont(font(), 0.65, true));
        else
            drawFitted(p, r.adjusted(4, 4, -4, -4), local(c.label), scaledFont(font(), 0.85, true));
    }

    /* the app's own actions, along the bottom, while Map mode shows bindings */
    void paintActions(QPainter &p)
    {
        if (!showActions()) return;
        for (int sa = 0; sa < OSI_SYSACT_COUNT; ++sa) {
            const int target = OSI_TARGET_SYSACT(sa);
            const bool on = mapping() && m_map == target;
            const QRectF r = actionRect(sa);
            p.setPen(QPen(on ? osiAccentDarkColor() : kPlateEdge, on ? 1.5 : 1));
            p.setBrush(on ? osiAccentColor() : kPlate);
            p.drawRoundedRect(r, 8, 8);
            p.setPen(on ? osiAccentInk() : kInk);
            QString text = local(osi_target_short_name(target));
            const QString b = bindingText(m_session, target).replace(QLatin1Char('\n'), QStringLiteral(" · "));
            drawFitted(p, r.adjusted(6, 0, -6, 0), text + QStringLiteral("  ") + b, scaledFont(font(), 0.78, true));
        }
    }

    osisession *m_session;
    std::function<void(int)> m_onPick;
    std::function<void(const QString &)> m_onHint;
    const osi_control *m_layout = nullptr;
    int m_n = 0;
    std::vector<char> m_lit;
    bool m_showBindings = false;
    int m_map = -2;
    Hold m_hold = None;
    int m_holdIdx = -1;          /* the part the mouse holds */
    int m_holdTarget = -1;       /* ... and its target, while it is down on it */
    int m_dragPort = -1;         /* the stick the mouse began on */
    int m_stickIdx = -1;
    unsigned m_stickMask = 0;
};

/* ---- ControllersWindow --------------------------------------------------------------- */

class ControllersWindow : public QWidget {
public:
    ControllersWindow(osisession *session, QWidget *parent);
    void present();
    void refresh();

protected:
    void keyPressEvent(QKeyEvent *e) override;
    void keyReleaseEvent(QKeyEvent *e) override;
    void showEvent(QShowEvent *e) override;
    void hideEvent(QHideEvent *e) override;
    void changeEvent(QEvent *e) override;
    /* Tab is a key of the console's, not focus traversal. */
    bool focusNextPrevChild(bool) override { return false; }

private:
    void letGo();
    void setMapState(int state);
    void bound(int target, const QString &what, const char *stolen);
    void pollCapture();
    void pollHeld();
    void pollSlow();
    void rebuildPads();
    void refreshPadPorts();

    osisession *m_session;
    SkinWidget *m_console = nullptr;
    QWidget *m_padArea = nullptr;
    QVBoxLayout *m_padBox = nullptr;
    std::vector<QWidget *> m_padRows;
    std::vector<QLabel *> m_padEff;       /* each pad's "drives joystick N" */
    unsigned m_padGen = ~0u;
    QPushButton *m_mapButton = nullptr;
    ElidedLabel *m_hint = nullptr;
    QTimer m_captureTimer;
    QTimer m_heldTimer;
    QTimer m_slowTimer;
    uint32_t m_swallow = 0;               /* the key Map took: its repeats and release too */
    /* -2 idle, -1 armed and waiting for a target, >= 0 waiting for a key or
     * gamepad button for that target. */
    int m_mapState = -2;
};

ControllersWindow::ControllersWindow(osisession *session, QWidget *parent)
    /* A dialog-type window, so a tiling compositor floats it: it is a panel
     * of fixed-size parts and nothing here wants more room. */
    : QWidget(parent, Qt::Dialog | Qt::WindowTitleHint | Qt::WindowCloseButtonHint | Qt::CustomizeWindowHint),
      m_session(session)
{
    setObjectName(QStringLiteral("controllers"));
    setWindowTitle(QStringLiteral("Controllers"));
    setProperty("osiHelpContext", QStringLiteral("controllers"));
    setFocusPolicy(Qt::StrongFocus);

    auto *root = new QVBoxLayout(this);
    /* Sized to its parts and kept there: a resizable panel gets tiled and its
     * parts stretched. */
    root->setSizeConstraint(QLayout::SetFixedSize);

    m_console = new SkinWidget(
        session,
        [this](int target) { setMapState(target); },
        [this](const QString &text) { m_hint->setText(text); });
    root->addWidget(m_console, 0, Qt::AlignHCenter);

    /* Gamepads: one row per pad, rebuilt as they come and go, in room for a
     * fixed number so the window does not change size when one is plugged in */
    auto *pads = new QGroupBox(QStringLiteral("Gamepads"));
    auto *gv = new QVBoxLayout(pads);
    m_padArea = new QWidget;
    m_padBox = new QVBoxLayout(m_padArea);
    m_padBox->setContentsMargins(0, 0, 0, 0);
    m_padBox->setSpacing(2);
    const int rowH = QComboBox().sizeHint().height() + 2;
    m_padArea->setFixedHeight(rowH * kMaxPadRows + m_padBox->spacing() * (kMaxPadRows - 1));
    m_padBox->setAlignment(Qt::AlignTop);
    gv->addWidget(m_padArea);
    root->addWidget(pads);

    auto *maprow = new QHBoxLayout;
    m_mapButton = new QPushButton(QStringLiteral("Map"));
    m_mapButton->setFocusPolicy(Qt::NoFocus);
    m_mapButton->setFixedWidth(qMax(m_mapButton->sizeHint().width(),
                                    m_mapButton->fontMetrics().horizontalAdvance(QStringLiteral("Done")) + 32));
    m_mapButton->setToolTip(QStringLiteral("Pick a part, then press a key or a gamepad button to give it"));
    connect(m_mapButton, &QPushButton::clicked, this, [this] { setMapState(m_mapState == -2 ? -1 : -2); });
    auto *defaults = new QPushButton(QStringLiteral("Defaults"));
    defaults->setFocusPolicy(Qt::NoFocus);
    defaults->setToolTip(QStringLiteral("Put every key and gamepad button back to its default"));
    connect(defaults, &QPushButton::clicked, this, [this] {
        osisession_bindings_reset(m_session);
        setMapState(m_mapState == -2 ? -2 : -1);
        m_hint->setText(QStringLiteral("Every control is back to its default."));
    });
    auto *bindings = new QCheckBox(QStringLiteral("Show bindings"));
    bindings->setFocusPolicy(Qt::NoFocus);
    bindings->setToolTip(QStringLiteral("Show the key and gamepad button each part has"));
    /* "controllers_show_bindings"; the older spellings are read when it is absent */
    int savedBindings = osisession_get_int(session, "controllers_show_bindings", -1);
    if (savedBindings < 0) savedBindings = osisession_get_int(session, "controllers_bindings", -1);
    if (savedBindings < 0) savedBindings = osisession_get_int(session, "controllers_key_names", -1);
    if (savedBindings < 0) savedBindings = osisession_get_int(session, "show_bindings", -1);
    bindings->setChecked(savedBindings > 0);
    connect(bindings, &QCheckBox::toggled, this, [this](bool on) {
        osisession_set_int(m_session, "controllers_show_bindings", on ? 1 : 0);
        m_console->setShowBindings(on);
    });
    m_console->setShowBindings(bindings->isChecked());
    maprow->addWidget(m_mapButton);
    maprow->addWidget(defaults);
    maprow->addWidget(bindings);
    maprow->addStretch(1);
    QAbstractButton *help = osiHelpButton(QStringLiteral("controllers"));
    maprow->addWidget(help);
    root->addLayout(maprow);
    m_hint = new ElidedLabel(true, 2);
    root->addWidget(m_hint);

    connect(&m_captureTimer, &QTimer::timeout, this, [this] { pollCapture(); });
    connect(&m_heldTimer, &QTimer::timeout, this, [this] { pollHeld(); });
    connect(&m_slowTimer, &QTimer::timeout, this, [this] { pollSlow(); });
    setMapState(-2);
    letGo();
    pollHeld();
}

/* Lets go of what the mouse holds in this window. */
void ControllersWindow::letGo()
{
    m_console->releaseAll();
}

/* ---- Map mode -------------------------------------------------------------------------- */

void ControllersWindow::setMapState(int state)
{
    m_mapState = state;
    if (state == -2) {
        m_captureTimer.stop();
        osisession_gamepad_capture_cancel(m_session);
        m_mapButton->setText(QStringLiteral("Map"));
        m_mapButton->setStyleSheet(QString());
        m_hint->setText(QStringLiteral("Press a key with the mouse to hold it; drag from a stick's middle to tilt "
                                       "it. Typing here goes to the Challenger as in the main window."));
    } else if (state == -1) {
        m_captureTimer.stop();
        osisession_gamepad_capture_cancel(m_session);
        m_mapButton->setText(QStringLiteral("Done"));
        m_mapButton->setStyleSheet(osiAccentFill());
        m_hint->setText(QStringLiteral("Click a part to remap it. Escape leaves Map."));
    } else {
        letGo();
        m_hint->setText(QStringLiteral("Press a key or a gamepad button for %1 (Escape cancels).")
                            .arg(local(osi_target_name(state))));
        osisession_gamepad_capture_begin(m_session);
        m_captureTimer.start(50);
    }
    m_console->setMap(m_mapState);
    pollHeld();
}

/* A binding was made: stay armed, since remapping several in a row is normal. */
void ControllersWindow::bound(int target, const QString &what, const char *stolen)
{
    setMapState(-1);
    m_hint->setText(stolen[0] ? QStringLiteral("%1 is now %2 (taken from %3)").arg(local(osi_target_name(target)), what, local(stolen))
                              : QStringLiteral("%1 is now %2").arg(local(osi_target_name(target)), what));
}

void ControllersWindow::pollCapture()
{
    int button;
    if (m_mapState < 0) { m_captureTimer.stop(); return; }
    if (!osisession_gamepad_capture_poll(m_session, &button)) return;
    char stolen[128] = "";
    const int target = m_mapState;
    osisession_binding_set_button(m_session, target, button, stolen, sizeof stolen);
    bound(target, local(osi_pad_button_name(button)), stolen);
}

/* ---- polling ---------------------------------------------------------------------------- */

/* What the console sees held, from every source, lit (25 Hz while visible). */
void ControllersWindow::pollHeld()
{
    m_console->pollHeld();
}

/* Hot-plugged pads and auto-assignment changes. */
void ControllersWindow::pollSlow()
{
    const unsigned gen = osisession_gamepad_generation(m_session);
    if (gen != m_padGen) {
        m_padGen = gen;
        rebuildPads();
    } else {
        refreshPadPorts();
    }
}

/* ---- gamepads --------------------------------------------------------------------------- */

void ControllersWindow::refreshPadPorts()
{
    for (int i = 0; i < (int)m_padEff.size(); ++i) {
        const int eff = osisession_gamepad_effective_port(m_session, i);
        const QString text = eff >= 0 ? QStringLiteral("drives joystick %1").arg(eff + 1) : QStringLiteral("drives nothing");
        if (m_padEff[(size_t)i]->text() != text) m_padEff[(size_t)i]->setText(text);
    }
}

/* One row per pad: its name, the joystick it drives and the one it is set to. */
void ControllersWindow::rebuildPads()
{
    for (QWidget *w : m_padRows) delete w;
    m_padRows.clear();
    m_padEff.clear();
    const int n = osisession_gamepad_count(m_session);
    if (n == 0) {
        auto *none = new QLabel(QStringLiteral("No gamepads connected"));
        none->setStyleSheet(QStringLiteral("color: gray;"));
        m_padBox->addWidget(none);
        m_padRows.push_back(none);
        return;
    }
    for (int i = 0; i < n && i < kMaxPadRows; ++i) {
        char name[128];
        osisession_gamepad_name(m_session, i, name, sizeof name);
        auto *row = new QWidget;
        auto *h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        auto *label = new ElidedLabel(false);
        label->setText(local(name));
        label->setToolTip(local(name));
        auto *eff = new QLabel;
        eff->setStyleSheet(QStringLiteral("color: gray;"));
        /* -1 = automatic (connection order), 0-1 = that joystick */
        auto *box = new QComboBox;
        box->setFocusPolicy(Qt::NoFocus);
        box->addItems({ QStringLiteral("Automatic"), QStringLiteral("Joystick 1"), QStringLiteral("Joystick 2") });
        const int assign = osisession_gamepad_assignment(m_session, i);
        box->setCurrentIndex(assign < 0 || assign > 1 ? 0 : assign + 1);
        connect(box, &QComboBox::currentIndexChanged, this, [this, i](int idx) {
            osisession_gamepad_assign(m_session, i, idx <= 0 ? -1 : idx - 1);
            refreshPadPorts();
        });
        h->addWidget(label, 1);
        h->addWidget(eff);
        h->addWidget(box);
        m_padBox->addWidget(row);
        m_padRows.push_back(row);
        m_padEff.push_back(eff);
    }
    if (n > kMaxPadRows) {
        /* the rest are in Preferences ▸ Input */
        m_padEff.back()->setToolTip(QStringLiteral("%1 more gamepads are listed in Preferences").arg(n - kMaxPadRows));
    }
    refreshPadPorts();
}

/* ---- the window ------------------------------------------------------------------------- */

void ControllersWindow::present()
{
    m_padGen = osisession_gamepad_generation(m_session);
    rebuildPads();
    show();
    raise();
}

void ControllersWindow::refresh()
{
    if (isVisible()) {
        letGo();
        pollHeld();
    }
}

void ControllersWindow::showEvent(QShowEvent *e)
{
    pollHeld();
    m_heldTimer.start(20);
    m_slowTimer.start(250);
    QWidget::showEvent(e);
}

void ControllersWindow::hideEvent(QHideEvent *e)
{
    m_heldTimer.stop();
    m_slowTimer.stop();
    setMapState(-2);
    letGo();
    QWidget::hideEvent(e);
}

/* Only what this window holds: the main window releases its own keys. */
void ControllersWindow::changeEvent(QEvent *e)
{
    if (e->type() == QEvent::ActivationChange && !isActiveWindow()) {
        letGo();
        osisession_release_all(m_session);
        m_swallow = 0;
    }
    QWidget::changeEvent(e);
}

void ControllersWindow::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_F9) {
        if (!e->isAutoRepeat()) hide();
        return;
    }
    if (e->key() == Qt::Key_F12) {
        if (!e->isAutoRepeat()) DebuggerWindow::toggleFor(parentWidget(), m_session);
        return;
    }
    const uint32_t ks = osiKeysymFromQt(e);
    if (m_swallow && ks == m_swallow) return;

    if (m_mapState != -2) {
        if (e->isAutoRepeat()) return;
        /* Esc backs out one step: a pending target, then Map itself */
        if (e->key() == Qt::Key_Escape) {
            m_swallow = ks;
            setMapState(m_mapState >= 0 ? -1 : -2);
            return;
        }
        if (m_mapState < 0 || !ks) return;      /* armed, or nothing to bind: nothing is typed */
        if (osiIsAppKey(e)) {
            m_hint->setText(QStringLiteral("F9, F11 and F12 are the app's and cannot be bound."));
            return;
        }
        char stolen[128] = "", name[48] = "";
        const int target = m_mapState;
        osisession_binding_set_key(m_session, target, ks, stolen, sizeof stolen);
        osisession_keysym_name(ks, name, sizeof name);
        m_swallow = ks;
        bound(target, local(name), stolen);
        return;
    }
    /* Otherwise what the main window does with it; a system action goes to
     * the main window's queue, as a gamepad's does. */
    if (!ks || osiIsAppKey(e)) { QWidget::keyPressEvent(e); return; }
    const int sa = osisession_key_sysaction(m_session, ks);
    if (sa >= 0) {
        if (!e->isAutoRepeat()) osisession_sysaction_post(m_session, sa);
        return;
    }
    if (!osiForwardKey(m_session, e, ks, true)) QWidget::keyPressEvent(e);
}

void ControllersWindow::keyReleaseEvent(QKeyEvent *e)
{
    if (e->isAutoRepeat()) return;
    const uint32_t ks = osiKeysymFromQt(e);
    if (m_swallow && ks == m_swallow) {
        m_swallow = 0;
        return;
    }
    if (m_mapState != -2 || !ks) return;
    if (!osiForwardKey(m_session, e, ks, false)) QWidget::keyReleaseEvent(e);
}

QPointer<ControllersWindow> g_window;

} // namespace

void osiControllersToggle(QWidget *parent, osisession *session)
{
    if (!g_window) g_window = new ControllersWindow(session, parent);
    if (g_window->isVisible()) g_window->hide();
    else g_window->present();
}

bool osiControllersVisible()
{
    return g_window && g_window->isVisible();
}

void osiControllersRefresh()
{
    if (g_window) g_window->refresh();
}
