#include "ui/StationeryDialog.h"
#include "core/ContactStore.h"
#include "core/MailSession.h"
#include "core/TokenStore.h"
#include "mock/MockGoogle.h"
#include "core/Stationery.h"
#include "core/Limits.h"
#include "ui/ComposeWindow.h"
#include "ui/Theme.h"

#include <QFile>
#include <QLineEdit>
#include <QCompleter>
#include <QAbstractItemView>
#include <QStringListModel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <memory>
#include <QTemporaryDir>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QListWidget>
#include <QAction>
#include <QComboBox>
#include <QProgressBar>
#include <QTextEdit>
#include <QToolBar>
#include <QtTest>

using zmail::limits::SizeLevel;


namespace {

// A signed-in session against the in-process mock Gmail, so the compose
// window has a contacts store. Synthetic example.com addresses only.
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

// Types text at the end of the field the way a user does (each key emits textEdited).
void typeAtEnd(QLineEdit *edit, const QString &text)
{
    edit->setFocus();
    edit->setCursorPosition(int(edit->text().size()));
    QTest::keyClicks(edit, text);
}

QStringList suggestions(QCompleter *comp)
{
    return static_cast<QStringListModel *>(comp->model())->stringList();
}

} // namespace

class TstCompose : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { zmail::ui::applyTheme(zmail::ui::ThemeMode::Light); }

    void eudoraHeaderBlockOrder()
    {
        ComposeWindow c;
        QCOMPARE(c.headerFieldOrder(), (QStringList{"To", "From", "Subject", "Cc", "Bcc", "Attached"}));
    }

    void formattingToolbar()
    {
        ComposeWindow c;
        QVERIFY(c.findChild<QToolBar *>(QStringLiteral("formatToolBar")));
        for (const char *n : {"actionBold", "actionItalic", "actionUnderline", "actionBullets", "actionNumbers",
                              "actionLink", "actionQuote"}) {
            QVERIFY2(c.findChild<QAction *>(QString::fromLatin1(n)), n);
        }
        auto *fmt = c.findChild<QComboBox *>(QStringLiteral("formatCombo"));
        QVERIFY(fmt);
        QCOMPARE(fmt->count(), 3); // HTML, Plain text, Markdown
    }

    void titleFollowsSubject()
    {
        ComposeWindow c;
        c.loadSampleReply();
        QVERIFY(c.windowTitle().startsWith(QStringLiteral("Re: Q4 budget review")));
        QVERIFY(c.windowTitle().endsWith(QStringLiteral("zmail 1.5.0")));
    }

    void sizeMeterLevelsAndSendBlocking()
    {
        ComposeWindow c;
        c.loadSampleReply();
        auto *send = c.findChild<QAction *>(QStringLiteral("actionSend"));
        QVERIFY(c.findChild<QProgressBar *>(QStringLiteral("sizeMeter")));
        QCOMPARE(c.sizeLevel(), SizeLevel::Ok);
        QVERIFY(send->isEnabled());

        // 15 MB of attachments -> about 20.5 MB encoded: warn, still sendable.
        c.setAttachments({{QStringLiteral("scan.pdf"), 15'000'000}});
        QCOMPARE(c.sizeLevel(), SizeLevel::Warn);
        QVERIFY(send->isEnabled());

        // 18.5 MB looks under 25 MB but is over the limit once base64-encoded.
        c.setAttachments({{QStringLiteral("video.mp4"), 18'500'000}});
        QCOMPARE(c.sizeLevel(), SizeLevel::Blocked);
        QVERIFY(!send->isEnabled());
        QVERIFY(c.encodedSize() > zmail::limits::kSendLimitBytes);
    }

    // Stationery, as in Eudora: messages kept as templates.
    void stationeryStoreKeepsTemplates()
    {
        QTemporaryDir dir;
        zmail::StationeryStore store(dir.filePath(QStringLiteral("sub/stationery.json")));
        QVERIFY(store.all().isEmpty());
        QVERIFY(store.save({QStringLiteral("Thanks"), {}, {}, QStringLiteral("Thank you"), QStringLiteral("Thanks very much!\nSteve")}));
        QVERIFY(store.save({QStringLiteral(" Away "), QStringLiteral("team@example.org"), QStringLiteral("boss@example.com"), {},
                            QStringLiteral("I'm out until Monday.")}));
        QVERIFY(!store.save({QStringLiteral("  "), {}, {}, {}, QStringLiteral("nameless")}));
        QList<zmail::Stationery> all = store.all();
        QCOMPARE(all.size(), 2);
        QCOMPARE(all.first().name, QStringLiteral("Away")); // by name, trimmed
        QCOMPARE(store.find(QStringLiteral("THANKS")).body, QStringLiteral("Thanks very much!\nSteve"));
        QVERIFY(store.find(QStringLiteral("nope")).name.isEmpty());
        // The same name replaces; a restart (another store on the file) sees it.
        QVERIFY(store.save({QStringLiteral("thanks"), {}, {}, QStringLiteral("Thank you"), QStringLiteral("Much obliged.")}));
        zmail::StationeryStore again(dir.filePath(QStringLiteral("sub/stationery.json")));
        QCOMPARE(again.all().size(), 2);
        QCOMPARE(again.find(QStringLiteral("Thanks")).body, QStringLiteral("Much obliged."));
        QVERIFY(again.remove(QStringLiteral("AWAY")));
        QVERIFY(!again.remove(QStringLiteral("Away")));
        QCOMPARE(store.all().size(), 1);
    }

    void stationeryDialogEditsTheList()
    {
        zmail::ui::StationeryDialog d({{QStringLiteral("Thanks"), {}, {}, QStringLiteral("Thank you"), QStringLiteral("Thanks!")}});
        auto *list = d.findChild<QListWidget *>(QStringLiteral("stationeryList"));
        QCOMPARE(list->count(), 1);
        QCOMPARE(d.findChild<QLineEdit *>(QStringLiteral("stationeryName"))->text(), QStringLiteral("Thanks"));
        d.findChild<QPushButton *>(QStringLiteral("stationeryNew"))->click();
        QCOMPARE(d.items().size(), 2);
        QCOMPARE(d.current(), 1);
        d.findChild<QLineEdit *>(QStringLiteral("stationeryName"))->setText(QStringLiteral("Away"));
        d.findChild<QLineEdit *>(QStringLiteral("stationeryTo"))->setText(QStringLiteral("team@example.org"));
        d.findChild<QLineEdit *>(QStringLiteral("stationerySubject"))->setText(QStringLiteral("Out of office"));
        d.findChild<QPlainTextEdit *>(QStringLiteral("stationeryBody"))->setPlainText(QStringLiteral("Back Monday."));
        QCOMPARE(list->item(1)->text(), QStringLiteral("Away"));
        QCOMPARE(d.items().last(), (zmail::Stationery{QStringLiteral("Away"), QStringLiteral("team@example.org"), {},
                                                      QStringLiteral("Out of office"), QStringLiteral("Back Monday.")}));
        QCOMPARE(d.items().first().body, QStringLiteral("Thanks!")); // the other one is untouched
        d.setCurrent(0);
        d.findChild<QPushButton *>(QStringLiteral("stationeryDelete"))->click();
        QCOMPARE(d.items().size(), 1);
        QCOMPARE(d.findChild<QLineEdit *>(QStringLiteral("stationeryName"))->text(), QStringLiteral("Away"));
        d.removeCurrent();
        QVERIFY(!d.findChild<QWidget *>(QStringLiteral("stationeryEditor"))->isEnabled());
    }

    void composeUsesAndSavesStationery()
    {
        QFile::remove(zmail::StationeryStore::defaultPath());
        const zmail::Stationery away{QStringLiteral("Away"), QStringLiteral("team@example.org"), QStringLiteral("boss@example.com"),
                                     QStringLiteral("Out of office"), QStringLiteral("I'm out until Monday.\nBack then.")};
        ComposeWindow c;
        auto *to = c.findChild<QLineEdit *>(QStringLiteral("fieldTo"));
        auto *cc = c.findChild<QLineEdit *>(QStringLiteral("fieldCc"));
        auto *subject = c.findChild<QLineEdit *>(QStringLiteral("fieldSubject"));
        auto *body = c.findChild<QTextEdit *>(QStringLiteral("composeBody"));
        QVERIFY(c.findChild<QWidget *>(QStringLiteral("stationeryButton")));
        c.setStationery(away);
        QCOMPARE(to->text(), QStringLiteral("team@example.org"));
        QCOMPARE(cc->text(), QStringLiteral("boss@example.com"));
        QCOMPARE(subject->text(), QStringLiteral("Out of office"));
        QVERIFY(body->toPlainText().startsWith(QStringLiteral("I'm out until Monday.\nBack then.")));
        QCOMPARE(c.message().text.section(QLatin1Char('\n'), 0, 0), QStringLiteral("I'm out until Monday."));

        // What is already filled in is kept: only the text is added.
        ComposeWindow r;
        r.findChild<QLineEdit *>(QStringLiteral("fieldTo"))->setText(QStringLiteral("dana@example.net"));
        r.findChild<QLineEdit *>(QStringLiteral("fieldSubject"))->setText(QStringLiteral("Re: Lunch"));
        r.setStationery(away);
        QCOMPARE(r.findChild<QLineEdit *>(QStringLiteral("fieldTo"))->text(), QStringLiteral("dana@example.net"));
        QCOMPARE(r.findChild<QLineEdit *>(QStringLiteral("fieldSubject"))->text(), QStringLiteral("Re: Lunch"));
        QVERIFY(r.findChild<QTextEdit *>(QStringLiteral("composeBody"))->toPlainText().startsWith(QStringLiteral("I'm out")));

        // Save This Message as Stationery: what was written, by name.
        ComposeWindow w;
        w.findChild<QLineEdit *>(QStringLiteral("fieldTo"))->setText(QStringLiteral("eli@example.com"));
        w.findChild<QLineEdit *>(QStringLiteral("fieldSubject"))->setText(QStringLiteral("Invoice"));
        w.findChild<QTextEdit *>(QStringLiteral("composeBody"))->setPlainText(QStringLiteral("Please find the invoice attached.\n\n"));
        QVERIFY(w.saveAsStationery(QStringLiteral(" Invoice cover ")));
        const zmail::Stationery saved = zmail::StationeryStore().find(QStringLiteral("invoice cover"));
        QCOMPARE(saved, (zmail::Stationery{QStringLiteral("Invoice cover"), QStringLiteral("eli@example.com"), {},
                                           QStringLiteral("Invoice"), QStringLiteral("Please find the invoice attached.")}));
        QVERIFY(!w.saveAsStationery(QStringLiteral("  ")));
        QFile::remove(zmail::StationeryStore::defaultPath());
    }

    // To/Cc/Bcc suggestions for the 1st, 2nd and 3rd recipient; a pick
    // replaces only the address being typed.
    void recipientAutocomplete_data()
    {
        QTest::addColumn<QString>("field");
        QTest::newRow("To") << QStringLiteral("fieldTo");
        QTest::newRow("Cc") << QStringLiteral("fieldCc");
        QTest::newRow("Bcc") << QStringLiteral("fieldBcc");
    }

    void recipientAutocomplete()
    {
        QFETCH(QString, field);
        SignedIn live;
        QVERIFY(live.ready());
        zmail::ContactStore *contacts = live.session->contacts();
        QVERIFY(contacts);
        contacts->addLocalContact(QStringLiteral("Alice Adams"), QStringLiteral("alice@example.com"));
        contacts->addLocalContact(QStringLiteral("Bob Brown"), QStringLiteral("bob@example.com"));
        contacts->addLocalContact(QStringLiteral("Carol Clark"), QStringLiteral("carol@example.com"));
        contacts->addLocalContact(QStringLiteral("Zoe Zimmer"), QStringLiteral("zoe@example.com"));

        ComposeWindow w;
        w.setSession(live.session.get());
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto *edit = w.findChild<QLineEdit *>(field);
        QVERIFY(edit);
        auto *comp = edit->findChild<QCompleter *>(field + QStringLiteral("Completer"));
        QVERIFY(comp);

        const QString alice = QStringLiteral("Alice Adams <alice@example.com>");
        const QString bob = QStringLiteral("Bob Brown <bob@example.com>");
        const QString carol = QStringLiteral("Carol Clark <carol@example.com>");
        const auto pick = [&](const QString &choice) {
            QVERIFY(suggestions(comp).contains(choice));
            // What the popup does when a row is chosen (click, Enter or Tab).
            emit comp->activated(choice);
        };
        const auto popupShown = [&] { return comp->popup()->isVisible(); };

        // 1st recipient.
        typeAtEnd(edit, QStringLiteral("ali"));
        QVERIFY(suggestions(comp).contains(alice));
        QVERIFY(popupShown());
        pick(alice);
        QCOMPARE(edit->text(), alice + QStringLiteral(", "));
        QCOMPARE(edit->cursorPosition(), int(edit->text().size()));
        QVERIFY(!popupShown());

        // 2nd recipient, after a comma (this used to show nothing).
        typeAtEnd(edit, QStringLiteral("b"));
        QVERIFY(suggestions(comp).contains(bob));
        QVERIFY(popupShown());
        typeAtEnd(edit, QStringLiteral("ob"));
        QVERIFY(suggestions(comp).contains(bob));
        QVERIFY(popupShown());
        pick(bob);
        QCOMPARE(edit->text(), alice + QStringLiteral(", ") + bob + QStringLiteral(", "));
        QCOMPARE(edit->cursorPosition(), int(edit->text().size()));
        QVERIFY(!popupShown());

        // A trailing comma with nothing after it: no suggestions, popup closed.
        typeAtEnd(edit, QStringLiteral("c"));
        QVERIFY(popupShown());
        QTest::keyClick(edit, Qt::Key_Backspace);
        QCOMPARE(edit->text(), alice + QStringLiteral(", ") + bob + QStringLiteral(", "));
        QVERIFY(suggestions(comp).isEmpty());
        QVERIFY(!popupShown());

        // 3rd recipient, with extra spaces after the comma.
        typeAtEnd(edit, QStringLiteral("  car"));
        QVERIFY(suggestions(comp).contains(carol));
        QVERIFY(popupShown());
        pick(carol);
        QCOMPARE(edit->text(), alice + QStringLiteral(", ") + bob + QStringLiteral(", ") + carol + QStringLiteral(", "));
        QVERIFY(!popupShown());

        // No match: popup closed.
        typeAtEnd(edit, QStringLiteral("qqq"));
        QVERIFY(suggestions(comp).isEmpty());
        QVERIFY(!popupShown());
        edit->clear();

        // Editing the 1st recipient of three replaces only that one.
        edit->setText(QStringLiteral("ali, ") + bob + QStringLiteral(", ") + carol);
        edit->setFocus();
        edit->setCursorPosition(3);
        QTest::keyClick(edit, Qt::Key_C);
        QTest::keyClick(edit, Qt::Key_Backspace);
        QCOMPARE(edit->text(), QStringLiteral("ali, ") + bob + QStringLiteral(", ") + carol);
        QVERIFY(suggestions(comp).contains(alice));
        QVERIFY(popupShown());
        pick(alice);
        QCOMPARE(edit->text(), alice + QStringLiteral(", ") + bob + QStringLiteral(", ") + carol);
        QCOMPARE(edit->cursorPosition(), int(alice.size()));

        // Editing the 2nd recipient of three replaces only that one.
        edit->setText(alice + QStringLiteral(", bo, ") + carol);
        edit->setFocus();
        edit->setCursorPosition(int(alice.size()) + 4);
        QTest::keyClick(edit, Qt::Key_B);
        QTest::keyClick(edit, Qt::Key_Backspace);
        QVERIFY(suggestions(comp).contains(bob));
        pick(bob);
        QCOMPARE(edit->text(), alice + QStringLiteral(", ") + bob + QStringLiteral(", ") + carol);

        // A quoted display name with a comma in it stays one recipient.
        const QString quoted = QStringLiteral("\"Zimmer, Zoe\" <zoe@example.com>");
        edit->setText(quoted + QStringLiteral(", bo"));
        typeAtEnd(edit, QStringLiteral("b"));
        QTest::keyClick(edit, Qt::Key_Backspace);
        QVERIFY(suggestions(comp).contains(bob));
        pick(bob);
        QCOMPARE(edit->text(), quoted + QStringLiteral(", ") + bob + QStringLiteral(", "));

        // Keyboard: Down then Enter picks the highlighted row, keeping earlier recipients.
        edit->setText(alice + QStringLiteral(", "));
        typeAtEnd(edit, QStringLiteral("bob"));
        QVERIFY(popupShown());
        // While the popup is open it has the keyboard, so the keys go to it.
        QVERIFY(comp->popup()->hasFocus());
        QTest::keyClick(comp->popup(), Qt::Key_Down);
        QVERIFY(popupShown());
        QTest::keyClick(comp->popup(), Qt::Key_Return);
        QCOMPARE(edit->text(), alice + QStringLiteral(", ") + bob + QStringLiteral(", "));
        QVERIFY(!popupShown());

        // Tab picks the highlighted row too.
        typeAtEnd(edit, QStringLiteral("car"));
        QVERIFY(popupShown());
        QTest::keyClick(comp->popup(), Qt::Key_Tab);
        QCOMPARE(edit->text(), alice + QStringLiteral(", ") + bob + QStringLiteral(", ") + carol + QStringLiteral(", "));
        QVERIFY(!popupShown());

        // Escape closes the popup and leaves the text alone.
        typeAtEnd(edit, QStringLiteral("car"));
        QVERIFY(popupShown());
        QTest::keyClick(comp->popup()->hasFocus() ? static_cast<QWidget *>(comp->popup()) : edit, Qt::Key_Escape);
        QVERIFY(!popupShown());
        QVERIFY(edit->text().endsWith(QStringLiteral(", car")));
    }
};

QTEST_MAIN(TstCompose)
#include "tst_compose.moc"
