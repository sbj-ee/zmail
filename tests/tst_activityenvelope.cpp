// The status bar's mail-activity envelope (ui/ActivityEnvelope): which way it
// flies, that a started flight always finishes, taking turns when sending and
// receiving at once, stopping when idle, the View menu switch, and the real
// window following a Gmail poll on the mock server. Fake mail only.
#include "MainWindow.hpp"
#include "core/MailSession.h"
#include "core/SyncEngine.h"
#include "core/TokenStore.h"
#include "mock/MockGoogle.h"
#include "ui/ActivityEnvelope.h"

#include <QAction>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStatusBar>
#include <QtTest>

#include <memory>

using namespace zmail;
using namespace zmail::ui;
using zmail::test::MockGoogle;
using Flight = ActivityEnvelope::Flight;

namespace {
QNetworkAccessManager *browserNam()
{
    static QNetworkAccessManager nam;
    return &nam;
}
} // namespace

class TstActivityEnvelope : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init() { QSettings().remove(QLatin1String(ActivityEnvelope::kSettingKey)); }

    void stillWhenNothingHappens()
    {
        ActivityEnvelope e;
        QCOMPARE(e.flight(), Flight::None);
        QVERIFY(e.toolTip().isEmpty());
        QVERIFY(e.sizeHint().width() > e.sizeHint().height()); // room to fly
    }

    void receivingFliesInAndAFlightAlwaysFinishes()
    {
        ActivityEnvelope e;
        e.show();
        e.setReceiving(true);
        QCOMPARE(e.flight(), Flight::Receive);
        QVERIFY(e.toolTip().contains(QStringLiteral("new mail")));
        // A quick poll: busy ends at once, but the envelope still lands.
        e.setReceiving(false);
        QCOMPARE(e.flight(), Flight::Receive);
        QTRY_VERIFY_WITH_TIMEOUT(e.progress() > 0.3, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(e.flight(), Flight::None, 3000);
        QVERIFY(e.toolTip().isEmpty());
    }

    void keepsFlyingWhileBusy()
    {
        ActivityEnvelope e;
        e.show();
        e.setSending(true);
        QCOMPARE(e.flight(), Flight::Send);
        QTest::qWait(ActivityEnvelope::kFlightMs * 2 + 200); // past two flights
        QCOMPARE(e.flight(), Flight::Send);
        e.setSending(false);
        QTRY_COMPARE_WITH_TIMEOUT(e.flight(), Flight::None, 3000);
    }

    void sendingAndReceivingTakeTurns()
    {
        ActivityEnvelope e;
        e.show();
        e.setReceiving(true);
        e.setSending(true);
        QCOMPARE(e.flight(), Flight::Receive); // the one already in the air
        QVERIFY(e.toolTip().contains(QStringLiteral("Sending and receiving")));
        QTRY_COMPARE_WITH_TIMEOUT(e.flight(), Flight::Send, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(e.flight(), Flight::Receive, 3000);
        e.setReceiving(false);
        e.setSending(false);
        QTRY_COMPARE_WITH_TIMEOUT(e.flight(), Flight::None, 3000);
    }

    void turnedOffItIsHiddenAndStill()
    {
        ActivityEnvelope e;
        e.show();
        e.setReceiving(true);
        e.setAnimationOn(false);
        QVERIFY(!e.isVisible());
        QCOMPARE(e.flight(), Flight::None);
        e.setSending(true);
        QCOMPARE(e.flight(), Flight::None); // nothing starts while off
        e.setAnimationOn(true);
        QVERIFY(e.isVisible());
        QVERIFY(e.flight() != Flight::None); // still busy: it picks up again
    }

    void viewMenuSwitchIsRemembered()
    {
        auto w = std::make_unique<MainWindow>();
        w->show();
        auto *env = w->statusBar()->findChild<ActivityEnvelope *>(QStringLiteral("activityEnvelope"));
        QVERIFY(env);
        QVERIFY(env->animationOn()); // on by default
        auto *a = w->findChild<QAction *>(QStringLiteral("actionAnimateActivity"));
        QVERIFY(a && a->isCheckable() && a->isChecked());
        a->setChecked(false);
        QVERIFY(!env->animationOn());
        QVERIFY(!QSettings().value(QLatin1String(ActivityEnvelope::kSettingKey), true).toBool());

        auto again = std::make_unique<MainWindow>();
        QVERIFY(!again->findChild<QAction *>(QStringLiteral("actionAnimateActivity"))->isChecked());
        QVERIFY(!again->statusBar()->findChild<ActivityEnvelope *>()->animationOn());
    }

    void theWindowFollowsAGmailPoll()
    {
        MockGoogle g;
        g.listen();
        g.seedSystemLabels();
        MemoryTokenStore store;
        SessionOptions o;
        o.client.status = ClientConfig::LoadStatus::Ok;
        o.client.config = g.clientConfig();
        o.store = &store;
        o.apiBase = g.apiBase();
        o.revokeUri = g.revokeUri();
        o.cachePathOverride = QStringLiteral(":memory:");
        o.contactsPathOverride = QStringLiteral(":memory:");
        o.rememberAccount = false;
        o.pollIntervalMs = 3600 * 1000;
        o.backoffBaseMs = 5;
        o.browserOpener = [](const QUrl &u) {
            QNetworkReply *r = browserNam()->get(QNetworkRequest(u));
            QObject::connect(r, &QNetworkReply::finished, r, &QObject::deleteLater);
            return true;
        };
        MailSession session(o);
        session.signIn();
        QVERIFY(QTest::qWaitFor([&] { return session.state() == MailSession::State::SignedIn; }, 10000));
        QVERIFY(QTest::qWaitFor([&] { return session.sync() && !session.sync()->isBusy(); }, 15000));
        MainWindow w;
        w.setSession(&session);
        QMetaObject::invokeMethod(&session, "ready");
        w.show();
        QVERIFY(QTest::qWaitFor([&] { return w.isLive(); }, 5000));
        auto *env = w.statusBar()->findChild<ActivityEnvelope *>();
        QVERIFY(env);
        QTRY_COMPARE_WITH_TIMEOUT(env->flight(), Flight::None, 3000);

        QSignalSpy busy(session.sync(), &SyncEngine::busyChanged);
        session.sync()->pollNow(true);
        QTRY_VERIFY_WITH_TIMEOUT(!busy.isEmpty(), 5000);
        QCOMPARE(busy.first().first().toBool(), true);
        QVERIFY(env->flight() == Flight::Receive);
        QTRY_VERIFY_WITH_TIMEOUT(!session.sync()->isBusy(), 10000);
        QCOMPARE(busy.last().first().toBool(), false);
        QVERIFY(!env->isReceiving());
        QTRY_COMPARE_WITH_TIMEOUT(env->flight(), Flight::None, 3000); // lands, then rests
    }
};

QTEST_MAIN(TstActivityEnvelope)
#include "tst_activityenvelope.moc"
