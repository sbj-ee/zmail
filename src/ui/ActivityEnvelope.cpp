#include "ActivityEnvelope.h"

#include "Theme.h"

#include <QEasingCurve>
#include <QPainter>
#include <QPainterPath>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>

namespace zmail::ui {

ActivityEnvelope::ActivityEnvelope(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("activityEnvelope"));
    setAccessibleName(tr("Mail activity"));
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_anim = new QVariantAnimation(this);
    m_anim->setStartValue(0.0);
    m_anim->setEndValue(1.0);
    m_anim->setDuration(kFlightMs);
    connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_t = v.toReal();
        update();
    });
    connect(m_anim, &QVariantAnimation::finished, this, &ActivityEnvelope::startNext);
}

QSize ActivityEnvelope::sizeHint() const
{
    const int h = fontMetrics().height();
    return {h * 4, h};
}

void ActivityEnvelope::setReceiving(bool on)
{
    if (m_receiving == on) {
        return;
    }
    m_receiving = on;
    updateToolTip();
    if (on && m_flight == Flight::None) {
        startNext();
    }
}

void ActivityEnvelope::setSending(bool on)
{
    if (m_sending == on) {
        return;
    }
    m_sending = on;
    updateToolTip();
    if (on && m_flight == Flight::None) {
        startNext();
    }
}

void ActivityEnvelope::setAnimationOn(bool on)
{
    m_on = on;
    setVisible(on);
    if (!on) {
        m_anim->stop();
        m_flight = Flight::None;
        m_t = 0;
    } else if (m_flight == Flight::None) {
        startNext();
    }
}

void ActivityEnvelope::startNext()
{
    Flight next = Flight::None;
    if (m_on) {
        if (m_receiving && m_sending) {
            next = m_last == Flight::Receive ? Flight::Send : Flight::Receive; // take turns
        } else if (m_receiving) {
            next = Flight::Receive;
        } else if (m_sending) {
            next = Flight::Send;
        }
    }
    m_flight = next;
    m_t = 0;
    if (next == Flight::None) {
        update(); // clear the last frame
        return;
    }
    m_last = next;
    // Arriving mail slows as it lands; outgoing mail speeds up as it leaves.
    m_anim->setEasingCurve(next == Flight::Receive ? QEasingCurve::OutCubic : QEasingCurve::InCubic);
    m_anim->start();
}

void ActivityEnvelope::updateToolTip()
{
    if (m_receiving && m_sending) {
        setToolTip(tr("Sending and receiving mail"));
    } else if (m_receiving) {
        setToolTip(tr("Checking for new mail"));
    } else if (m_sending) {
        setToolTip(tr("Sending mail"));
    } else {
        setToolTip(QString());
    }
}

void ActivityEnvelope::paintEvent(QPaintEvent *)
{
    if (m_flight == Flight::None) {
        return;
    }
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor ink = readableOn(palette().color(QPalette::Highlight), palette().color(QPalette::Window), 3.0);

    // The envelope: about 60% of the row's height, a little wider than tall.
    const qreal eh = std::round(height() * 0.6);
    const qreal ew = std::round(eh * 1.45);
    const qreal travel = width() - ew - 2;
    const bool in = m_flight == Flight::Receive;
    // Receive: right edge -> left; send: left -> right edge.
    const qreal x = 1 + (in ? (1 - m_t) * travel : m_t * travel);
    const qreal y = (height() - eh) / 2 - std::sin(m_t * M_PI) * height() * 0.12; // a slight arc
    // Fade in at the start and out at the end of each flight, by elapsed time
    // (not the eased position, which lingers near one end).
    const qreal elapsed = qreal(m_anim->currentTime()) / kFlightMs;
    const qreal fade = std::clamp(std::min(elapsed, 1 - elapsed) / 0.15, 0.0, 1.0);
    p.setOpacity(fade);

    // Speed lines trailing behind it, shorter as it slows (receive) or longer
    // as it speeds up (send).
    const qreal speed = in ? 1 - m_t : m_t;
    QPen trail(ink, 1.2, Qt::SolidLine, Qt::RoundCap);
    p.setPen(trail);
    const qreal len = 3 + speed * ew * 0.9;
    for (int i = 0; i < 3; ++i) {
        const qreal ly = y + eh * (0.25 + 0.25 * i);
        const qreal l = len * (i == 1 ? 1.0 : 0.65);
        if (in) {
            p.drawLine(QPointF(x + ew + 2, ly), QPointF(x + ew + 2 + l, ly));
        } else {
            p.drawLine(QPointF(x - 2, ly), QPointF(x - 2 - l, ly));
        }
    }

    const QRectF body(x, y, ew, eh);
    QColor fill = ink;
    fill.setAlphaF(0.15);
    p.setPen(QPen(ink, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(fill);
    p.drawRoundedRect(body, 1.5, 1.5);
    QPainterPath flap;
    flap.moveTo(body.topLeft() + QPointF(0.8, 0.8));
    flap.lineTo(body.center().x(), body.top() + eh * 0.58);
    flap.lineTo(body.topRight() + QPointF(-0.8, 0.8));
    p.setBrush(Qt::NoBrush);
    p.drawPath(flap);
}

} // namespace zmail::ui
