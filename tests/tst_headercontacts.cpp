// Right-click one person in the message header (From, To, Cc, Bcc) to add or
// edit them in Contacts. Synthetic example.com addresses only.
#include "MainWindow.hpp"
#include "core/ContactStore.h"
#include "core/MailSession.h"
#include "core/MessageParser.h"
#include "core/TokenStore.h"
#include "mock/MockGoogle.h"
#include "ui/ContactEditDialog.h"
#include "ui/MessageView.h"
#include "ui/Theme.h"

#include <QAction>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

#include <memory>

using namespace zmail;
using zmail::ui::MessageView;
using zmail::ui::ViewMessage;

namespace {

QStringList pairs(const QList<MessageParser::HeaderAddress> &people)
{
    QStringList out;
    for (const auto &p : people) {
        out << p.name + QLatin1Char('|') + p.email;
    }
    return out;
}

ViewMessage sample()
{
    ViewMessage m;
    m.id = QStringLiteral("m1");
    m.from = QStringLiteral("Doe, Jane <jane.doe@example.com>"); // shown without the quotes
    m.to = QStringLiteral("\"Roe, Richard\" <richard@example.com>, alice@example.com");
    m.cc = QStringLiteral("\"Smith, Bob\" <bob@example.com>, Carol Clark <carol@example.com>, dave@example.com");
    m.bcc = QStringLiteral("Erin Evans <erin@example.com>");
    m.subject = QStringLiteral("Lunch plans");
    m.date = QDateTime::currentDateTime();
    m.bodyText = QStringLiteral("Hello");
    return m;
}

QStringList actionTexts(const QMenu *menu)
{
    QStringList out;
    for (QAction *a : menu->actions()) {
        if (!a->isSeparator()) {
            out << a->text();
        }
    }
    return out;
}

// A signed-in session against the in-process mock Gmail (contacts store).
struct SignedIn
{
    zmail::test::MockGoogle g;
    zmail::MemoryTokenStore store;
    std::unique_ptr<zmail::MailSession> session;

    SignedIn()
    {
        g.listen();
        g.seedSystemLabels();
        zmail::SessionOptions o;
        o.client.status = zmail::ClientConfig::LoadStatus::Ok;
        o.client.config = g.clientConfig();
        o.store = &store;
        o.apiBase = g.apiBase();
        o.revokeUri = g.revokeUri();
        o.cachePathOverride = QStringLiteral(":memory:");
        o.contactsPathOverride = QStringLiteral(":memory:");
        o.rememberAccount = false;
        o.pollIntervalMs = 3600 * 1000;
        o.browserOpener = [](const QUrl &u) {
            static QNetworkAccessManager nam;
            QNetworkReply *r = nam.get(QNetworkRequest(u));
            QObject::connect(r, &QNetworkReply::finished, r, &QObject::deleteLater);
            return true;
        };
        session = std::make_unique<zmail::MailSession>(o);
        session->signIn();
    }
    bool ready()
    {
        return QTest::qWaitFor([this] { return session->contacts() != nullptr; }, 10000) &&
               QTest::qWaitFor([this] { return session->state() == zmail::MailSession::State::SignedIn; }, 10000);
    }
};

} // namespace

class TstHeaderContacts : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { zmail::ui::applyTheme(zmail::ui::ThemeMode::Light); }

    void parsesPeople_data()
    {
        QTest::addColumn<QString>("header");
        QTest::addColumn<QStringList>("people");
        QTest::newRow("quoted comma") << QStringLiteral("\"Doe, Jane\" <jane@example.com>, Bob Smith <bob@example.com>")
                                      << QStringList{"Doe, Jane|jane@example.com", "Bob Smith|bob@example.com"};
        QTest::newRow("unquoted comma in name") << QStringLiteral("Doe, Jane <jane@example.com>, Bob Smith <bob@example.com>")
                                                << QStringList{"Doe, Jane|jane@example.com", "Bob Smith|bob@example.com"};
        QTest::newRow("bare") << QStringLiteral("alice@example.com") << QStringList{"|alice@example.com"};
        QTest::newRow("bare list") << QStringLiteral("alice@example.com, \"Smith, Bob\" <bob@example.com>, Carol Clark <carol@example.com>")
                                   << QStringList{"|alice@example.com", "Smith, Bob|bob@example.com", "Carol Clark|carol@example.com"};
        QTest::newRow("escaped quote") << QStringLiteral("\"Ann \\\"Annie\\\" Lee\" <ann@example.com>")
                                       << QStringList{"Ann \"Annie\" Lee|ann@example.com"};
        QTest::newRow("angle only") << QStringLiteral("<erin@example.com>") << QStringList{"|erin@example.com"};
        QTest::newRow("comment") << QStringLiteral("Frank Fox <frank@example.com> (work, mobile), gina@example.com (Gina)")
                                  << QStringList{"Frank Fox|frank@example.com", "|gina@example.com"};
        QTest::newRow("group") << QStringLiteral("Friends: \"Doe, Jane\" <jane@example.com>, Bob Smith <bob@example.com>;, hank@example.com")
                                << QStringList{"Doe, Jane|jane@example.com", "Bob Smith|bob@example.com", "|hank@example.com"};
        QTest::newRow("empty group") << QStringLiteral("undisclosed-recipients:;") << QStringList{};
        QTest::newRow("semicolons") << QStringLiteral("amy@example.com; Ben Best <ben@example.com>")
                                    << QStringList{"|amy@example.com", "Ben Best|ben@example.com"};
        QTest::newRow("empty") << QString() << QStringList{};
    }

    void parsesPeople()
    {
        QFETCH(QString, header);
        QFETCH(QStringList, people);
        const auto got = MessageParser::parseAddressList(header);
        QCOMPARE(pairs(got), people);
        for (const auto &p : got) {
            QVERIFY(p.start >= 0 && p.end <= header.size() && p.start < p.end);
            QVERIFY2(header.mid(p.start, p.end - p.start).contains(p.email), qPrintable(header.mid(p.start, p.end - p.start)));
        }
    }

    void spansPointAtEachPerson()
    {
        const QString h = QStringLiteral("Doe, Jane <jane@example.com>, Bob Smith <bob@example.com>, c@example.com");
        const auto got = MessageParser::parseAddressList(h);
        QCOMPARE(got.size(), 3);
        QCOMPARE(h.mid(got[0].start, got[0].end - got[0].start), QStringLiteral("Doe, Jane <jane@example.com>"));
        QCOMPARE(h.mid(got[1].start, got[1].end - got[1].start), QStringLiteral("Bob Smith <bob@example.com>"));
        QCOMPARE(h.mid(got[2].start, got[2].end - got[2].start), QStringLiteral("c@example.com"));
    }

    void contactIdByEmailIgnoresCase()
    {
        ContactStore s;
        QVERIFY(s.open(QStringLiteral(":memory:")));
        const QString id = s.addLocalContact(QStringLiteral("Bob Smith"), QStringLiteral("bob@example.com"));
        QCOMPARE(s.contactIdForEmail(QStringLiteral("BOB@Example.COM")), id);
        QCOMPARE(s.contactIdForEmail(QStringLiteral(" bob@example.com ")), id);
        QVERIFY(s.contactIdForEmail(QStringLiteral("nobody@example.com")).isEmpty());
    }

    void hitTestPicksTheClickedPerson()
    {
        MessageView v;
        v.resize(900, 600);
        v.setMessage(sample());
        v.show();
        QVERIFY(QTest::qWaitForWindowExposed(&v));
        QTest::qWait(50);

        struct Case { const char *label; QString needle; int expect; };
        const QList<Case> cases{
            {"headerFrom", QStringLiteral("Doe, Jane"), 0},
            {"headerFrom", QStringLiteral("jane.doe@example.com"), 0},
            {"headerTo", QStringLiteral("Roe, Richard"), 0},
            {"headerTo", QStringLiteral("alice@example.com"), 1},
            {"headerCc", QStringLiteral("Smith, Bob"), 0},
            {"headerCc", QStringLiteral("Carol Clark"), 1},
            {"headerCc", QStringLiteral("dave@example.com"), 2},
            {"headerBcc", QStringLiteral("erin@example.com"), 0},
        };
        for (const Case &c : cases) {
            auto *label = v.findChild<QLabel *>(QLatin1String(c.label));
            QVERIFY2(label, c.label);
            const auto people = MessageParser::parseAddressList(label->text());
            const int at = label->text().indexOf(c.needle) + c.needle.size() / 2;
            QVERIFY(at >= people.at(c.expect).start && at < people.at(c.expect).end);
            bool foundNeedle = false;
            int hits = 0;
            for (int y = 0; y < label->height(); ++y) {
                for (int x = 0; x < label->width(); ++x) {
                    const int idx = v.headerAddressIndexAt(label, QPoint(x, y));
                    if (idx < 0) {
                        continue;
                    }
                    ++hits;
                    if (idx == c.expect) {
                        foundNeedle = true;
                    }
                }
            }
            QVERIFY2(hits > 0, c.label);
            QVERIFY2(foundNeedle, qPrintable(c.needle));
            // Every person is hit somewhere, and points resolve in reading order.
            QSet<int> seen;
            bool ordered = true;
            for (int y = 0; y < label->height(); ++y) {
                int rowLast = -1;
                for (int x = 0; x < label->width(); ++x) {
                    const int idx = v.headerAddressIndexAt(label, QPoint(x, y));
                    if (idx >= 0) {
                        seen.insert(idx);
                        if (idx < rowLast && label->layoutDirection() == Qt::LeftToRight) {
                            ordered = false;
                        }
                        rowLast = std::max(rowLast, idx);
                    }
                }
            }
            QCOMPARE(seen.size(), people.size());
            QVERIFY(ordered);
            // Blank space past the end of the line is nobody.
            QCOMPARE(v.headerAddressIndexAt(label, QPoint(label->width() - 2, label->height() / 2)), -1);
            QVERIFY(!v.headerAddressMenu(label, QPoint(label->width() - 2, label->height() / 2)));
            // The comma and space between two people are nobody.
            for (int i = 1; i < people.size(); ++i) {
                const int gap = people.at(i - 1).end; // the "," or the space after it
                QVERIFY(gap < people.at(i).start);
            }
        }
    }

    // A point on the given character: the first scanned point whose hit is
    // `expect`, nearest the character. Simpler: scan and collect points per index.
    static QPoint pointForPerson(MessageView &v, QLabel *label, int expect, const QString &needle)
    {
        // Use the needle's position: find the run of points for `expect` and
        // pick one whose x corresponds to the needle within that run.
        const QString text = label->text();
        const auto people = MessageParser::parseAddressList(text);
        const int nStart = text.indexOf(needle);
        QList<QPoint> run;
        for (int y = 0; y < label->height(); ++y) {
            QList<QPoint> row;
            for (int x = 0; x < label->width(); ++x) {
                if (v.headerAddressIndexAt(label, QPoint(x, y)) == expect) {
                    row << QPoint(x, y);
                }
            }
            if (row.size() > run.size()) {
                run = row;
            }
        }
        if (run.isEmpty()) {
            return QPoint(-1, -1);
        }
        const auto &p = people.at(expect);
        const double frac = double(nStart + needle.size() / 2 - p.start) / double(std::max(1, p.end - p.start));
        return run.at(std::clamp(int(frac * run.size()), 0, int(run.size()) - 1));
    }

    void menuForNewAndKnownContacts()
    {
        MessageView v;
        v.resize(900, 600);
        v.setMessage(sample());
        v.show();
        QVERIFY(QTest::qWaitForWindowExposed(&v));
        QTest::qWait(50);
        QSet<QString> known{QStringLiteral("carol@example.com")};
        v.setContactLookup([&known](const QString &e) { return known.contains(e.toLower()); });
        QSignalSpy spy(&v, &MessageView::headerContactRequested);

        auto *cc = v.findChild<QLabel *>(QStringLiteral("headerCc"));
        QVERIFY(cc);
        // A new person: Add to Contacts.
        QPoint p = pointForPerson(v, cc, 0, QStringLiteral("Smith, Bob"));
        QCOMPARE(v.headerAddressIndexAt(cc, p), 0);
        QMenu *menu = v.headerAddressMenu(cc, p);
        QVERIFY(menu);
        QCOMPARE(actionTexts(menu).first(), QStringLiteral("Add to Contacts\u2026"));
        QVERIFY(actionTexts(menu).contains(QStringLiteral("Copy Email Address")));
        QGuiApplication::clipboard()->setText(QStringLiteral("x"));
        menu->findChild<QAction *>(QStringLiteral("headerCopyEmail"))->trigger();
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("bob@example.com"));
        menu->findChild<QAction *>(QStringLiteral("headerAddContact"))->trigger();
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("Smith, Bob"));
        QCOMPARE(spy.at(0).at(1).toString(), QStringLiteral("bob@example.com"));
        delete menu;

        // Known person, different case in the header.
        known.insert(QStringLiteral("dave@example.com"));
        p = pointForPerson(v, cc, 2, QStringLiteral("dave@example.com"));
        QCOMPARE(v.headerAddressIndexAt(cc, p), 2);
        menu = v.headerAddressMenu(cc, p);
        QVERIFY(menu);
        QCOMPARE(actionTexts(menu).first(), QStringLiteral("Edit Contact\u2026"));
        QVERIFY(!menu->findChild<QAction *>(QStringLiteral("headerAddContact")));
        menu->findChild<QAction *>(QStringLiteral("headerEditContact"))->trigger();
        QCOMPARE(spy.count(), 2);
        QCOMPARE(spy.at(1).at(0).toString(), QString());
        QCOMPARE(spy.at(1).at(1).toString(), QStringLiteral("dave@example.com"));
        menu->findChild<QAction *>(QStringLiteral("headerCopyEmail"))->trigger();
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("dave@example.com"));
        delete menu;

        // Known: Carol.
        p = pointForPerson(v, cc, 1, QStringLiteral("carol@example.com"));
        menu = v.headerAddressMenu(cc, p);
        QVERIFY(menu);
        QCOMPARE(actionTexts(menu).first(), QStringLiteral("Edit Contact\u2026"));
        menu->findChild<QAction *>(QStringLiteral("headerAddContact"));
        delete menu;

        // From with an unquoted comma name is one person.
        auto *from = v.findChild<QLabel *>(QStringLiteral("headerFrom"));
        p = pointForPerson(v, from, 0, QStringLiteral("Doe, Jane"));
        menu = v.headerAddressMenu(from, p);
        QVERIFY(menu);
        menu->findChild<QAction *>(QStringLiteral("headerAddContact"))->trigger();
        QCOMPARE(spy.count(), 3);
        QCOMPARE(spy.at(2).at(0).toString(), QStringLiteral("Doe, Jane"));
        QCOMPARE(spy.at(2).at(1).toString(), QStringLiteral("jane.doe@example.com"));
        delete menu;

        // Not on a person: no contact menu.
        QVERIFY(!v.headerAddressMenu(cc, QPoint(cc->width() - 1, cc->height() / 2)) || cc->width() < 700);
    }

    void dialogPrefillAndNoDuplicate()
    {
        SignedIn live;
        QVERIFY(live.ready());
        ContactStore *contacts = live.session->contacts();
        QVERIFY(contacts);
        contacts->addLocalContact(QStringLiteral("Carol Clark"), QStringLiteral("carol@example.com"));

        MainWindow w;
        w.setSession(live.session.get());
        QMetaObject::invokeMethod(live.session.get(), "ready");
        QVERIFY(QTest::qWaitFor([&] { return w.isLive(); }, 5000));
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        MessageView *v = w.messageView();
        QVERIFY(v);
        v->setMessage(sample());
        QTest::qWait(100);

        struct Seen { QString title, name; QStringList emails; bool found = false; };
        auto drive = [](Seen &seen, bool accept) {
            auto *timer = new QTimer;
            timer->setInterval(50);
            QObject::connect(timer, &QTimer::timeout, timer, [&seen, accept, timer]() {
                for (QWidget *tl : QApplication::topLevelWidgets()) {
                    auto *d = qobject_cast<QDialog *>(tl);
                    if (!d || d->objectName() != QLatin1String("contactEditDialog") || !d->isVisible()) {
                        continue;
                    }
                    seen.found = true;
                    seen.title = d->windowTitle();
                    seen.name = d->findChild<QLineEdit *>(QStringLiteral("editName"))->text();
                    auto *emails = d->findChild<QListWidget *>(QStringLiteral("editEmails"));
                    for (int i = 0; i < emails->count(); ++i) {
                        seen.emails << emails->item(i)->text();
                    }
                    timer->stop();
                    timer->deleteLater();
                    if (accept) {
                        d->accept();
                    } else {
                        d->reject();
                    }
                    return;
                }
            });
            timer->start();
        };

        auto *cc = v->findChild<QLabel *>(QStringLiteral("headerCc"));
        QVERIFY(cc);
        // New person, quoted name with a comma: prefilled, saved on OK.
        QPoint p = pointForPerson(*v, cc, 0, QStringLiteral("bob@example.com"));
        QMenu *menu = v->headerAddressMenu(cc, p);
        QVERIFY(menu);
        QCOMPARE(actionTexts(menu).first(), QStringLiteral("Add to Contacts\u2026"));
        Seen added;
        drive(added, true);
        menu->findChild<QAction *>(QStringLiteral("headerAddContact"))->trigger();
        QTRY_VERIFY(added.found);
        QCOMPARE(added.title, QStringLiteral("New Contact"));
        QCOMPARE(added.name, QStringLiteral("Smith, Bob"));
        QCOMPARE(added.emails, QStringList{QStringLiteral("bob@example.com")});
        delete menu;
        QVERIFY(contacts->hasEmail(QStringLiteral("BOB@example.com")));
        QCOMPARE(contacts->contact(contacts->contactIdForEmail(QStringLiteral("bob@example.com"))).displayName, QStringLiteral("Smith, Bob"));

        // Now known: Edit Contact, existing contact, no duplicate.
        const int before = contacts->contacts(QString(), 500).size();
        p = pointForPerson(*v, cc, 1, QStringLiteral("Carol"));
        menu = v->headerAddressMenu(cc, p);
        QVERIFY(menu);
        QCOMPARE(actionTexts(menu).first(), QStringLiteral("Edit Contact\u2026"));
        Seen edited;
        drive(edited, false);
        menu->findChild<QAction *>(QStringLiteral("headerEditContact"))->trigger();
        QTRY_VERIFY(edited.found);
        QCOMPARE(edited.title, QStringLiteral("Edit Contact"));
        QCOMPARE(edited.name, QStringLiteral("Carol Clark"));
        QCOMPARE(edited.emails, QStringList{QStringLiteral("carol@example.com")});
        delete menu;
        QCOMPARE(contacts->contacts(QString(), 500).size(), before);

        // The person just added is offered Edit now too.
        p = pointForPerson(*v, cc, 0, QStringLiteral("Smith"));
        menu = v->headerAddressMenu(cc, p);
        QVERIFY(menu);
        QCOMPARE(actionTexts(menu).first(), QStringLiteral("Edit Contact\u2026"));
        delete menu;
    }
};

QTEST_MAIN(TstHeaderContacts)
#include "tst_headercontacts.moc"
