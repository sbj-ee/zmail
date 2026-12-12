// Quiet hours (core/QuietHours): the window, including one that crosses
// midnight, and the QSettings round trip.
#include "core/QuietHours.h"

#include <QSettings>
#include <QStandardPaths>
#include <QTest>

using namespace zmail;

class TstQuietHours : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init() { QSettings().clear(); }

    void sameDayWindowIncludesFromButNotTo()
    {
        QuietHours q;
        q.enabled = true;
        q.from = QTime(13, 0);
        q.to = QTime(14, 30);
        QVERIFY(!q.contains(QTime(12, 59, 59)));
        QVERIFY(q.contains(QTime(13, 0)));
        QVERIFY(q.contains(QTime(14, 29, 59)));
        QVERIFY(!q.contains(QTime(14, 30)));
        QVERIFY(!q.contains(QTime(23, 0)));
    }

    void windowCrossingMidnight()
    {
        QuietHours q;
        q.enabled = true; // the defaults: 22:00 to 07:00
        QCOMPARE(q.from, QTime(22, 0));
        QCOMPARE(q.to, QTime(7, 0));
        QVERIFY(q.contains(QTime(22, 0)));
        QVERIFY(q.contains(QTime(23, 59, 59)));
        QVERIFY(q.contains(QTime(0, 0)));
        QVERIFY(q.contains(QTime(6, 59, 59)));
        QVERIFY(!q.contains(QTime(7, 0)));
        QVERIFY(!q.contains(QTime(12, 0)));
        QVERIFY(!q.contains(QTime(21, 59, 59)));
    }

    void neverMutesWhenDisabledEmptyOrInvalid()
    {
        QuietHours q;
        q.from = QTime(22, 0);
        q.to = QTime(7, 0);
        QVERIFY(!q.contains(QTime(23, 0))); // off by default
        q.enabled = true;
        q.to = q.from; // from == to is an empty window, not "all day"
        QVERIFY(!q.contains(QTime(22, 0)));
        QVERIFY(!q.contains(QTime(3, 0)));
        q.to = QTime(); // invalid
        QVERIFY(!q.contains(QTime(23, 0)));
        q.to = QTime(7, 0);
        QVERIFY(!q.contains(QTime())); // an invalid time is not quiet
    }

    void savesAndLoads()
    {
        const QuietHours none = QuietHours::load(); // nothing stored: defaults, off
        QVERIFY(!none.enabled);
        QCOMPARE(none.from, QTime(22, 0));
        QCOMPARE(none.to, QTime(7, 0));

        QuietHours q;
        q.enabled = true;
        q.from = QTime(23, 15);
        q.to = QTime(6, 45);
        q.save();
        QCOMPARE(QuietHours::load(), q);
        QCOMPARE(QSettings().value(QLatin1String(QuietHours::kFromKey)).toString(), QStringLiteral("23:15"));
    }

    void badStoredTimesFallBackToDefaults()
    {
        QSettings s;
        s.setValue(QLatin1String(QuietHours::kEnabledKey), true);
        s.setValue(QLatin1String(QuietHours::kFromKey), QStringLiteral("not a time"));
        s.setValue(QLatin1String(QuietHours::kToKey), QStringLiteral("25:99"));
        const QuietHours q = QuietHours::load();
        QVERIFY(q.enabled);
        QCOMPARE(q.from, QTime(22, 0));
        QCOMPARE(q.to, QTime(7, 0));
    }
};

QTEST_MAIN(TstQuietHours)
#include "tst_quiethours.moc"
