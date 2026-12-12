#pragma once

#include <QWidget>

class QVariantAnimation;

namespace zmail::ui {

// The status bar's mail-activity envelope. While mail is being fetched
// (SyncEngine::busyChanged) an envelope flies in from the right; while a
// message is being sent (Sender::sendingChanged) one flies out to the right.
// Both at once take turns. A flight that has started always finishes, so even
// a quick poll shows one; when nothing is happening it draws nothing and runs
// no timer. View > Animate Mail Activity turns it off (hidden, no timer).
class ActivityEnvelope : public QWidget
{
    Q_OBJECT

public:
    enum class Flight { None, Receive, Send };

    static constexpr int kFlightMs = 900;
    static constexpr const char *kSettingKey = "ui/animateActivity"; // default on

    explicit ActivityEnvelope(QWidget *parent = nullptr);

    void setReceiving(bool on);
    void setSending(bool on);
    bool isReceiving() const { return m_receiving; }
    bool isSending() const { return m_sending; }

    // View > Animate Mail Activity. Off: hidden and still.
    void setAnimationOn(bool on);
    bool animationOn() const { return m_on; }

    Flight flight() const { return m_flight; } // the one in the air, if any
    qreal progress() const { return m_t; }     // 0..1 through it

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void startNext(); // the next flight, or stop if nothing is happening
    void updateToolTip();

    QVariantAnimation *m_anim = nullptr;
    bool m_receiving = false;
    bool m_sending = false;
    bool m_on = true;
    Flight m_flight = Flight::None;
    Flight m_last = Flight::None;
    qreal m_t = 0;
};

} // namespace zmail::ui
