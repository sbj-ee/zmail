// A filter's "run a program" action (core/RuleCommand): the off-by-default
// switch, what counts as a program, that nothing goes through a shell, the
// environment the program gets, and the cap and time limit. Real scripts in a
// temporary folder; example.com addresses only.
#include "core/RuleCommand.h"

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace zmail;

namespace {
// An executable /bin/sh script; its path.
QString script(const QTemporaryDir &dir, const QString &name, const QByteArray &body)
{
    const QString path = dir.filePath(name);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        return {};
    }
    f.write("#!/bin/sh\n" + body);
    f.close();
    QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::ExeOwner | QFileDevice::ExeUser);
    return path;
}

QByteArray slurp(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

Rule ruleFor(const QString &program, const QString &args = {})
{
    Rule r;
    r.name = QStringLiteral("Test");
    r.command = program;
    r.commandArgs = args;
    return r;
}
} // namespace

class TstRuleCommand : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init() { QSettings().remove(QLatin1String(RuleCommandRunner::kAllowKey)); }

    void offByDefault()
    {
        QVERIFY(!RuleCommandRunner::allowed());
        QTemporaryDir dir;
        const QString out = dir.filePath(QStringLiteral("out"));
        const QString prog = script(dir, QStringLiteral("p.sh"), "echo ran > \"$1\"\n");
        RuleCommandRunner r;
        QCOMPARE(r.run(ruleFor(prog, out), {}, QStringLiteral("id1")), RuleCommandRunner::Result::NotAllowed);
        QTest::qWait(300);
        QVERIFY(!QFile::exists(out));
        QCOMPARE(r.started(), 0);

        RuleCommandRunner::setAllowed(true);
        QVERIFY(RuleCommandRunner::allowed());
        RuleCommandRunner::setAllowed(false);
        QVERIFY(!RuleCommandRunner::allowed());
    }

    void aRuleWithoutACommandDoesNothing()
    {
        RuleCommandRunner::setAllowed(true);
        RuleCommandRunner r;
        QCOMPARE(r.run(ruleFor(QString()), {}, QStringLiteral("x")), RuleCommandRunner::Result::NoCommand);
        QCOMPARE(r.run(ruleFor(QStringLiteral("   ")), {}, QStringLiteral("x")), RuleCommandRunner::Result::NoCommand);
    }

    void onlyAnAbsolutePathToAnExecutableFileIsAProgram()
    {
        QTemporaryDir dir;
        const QString good = script(dir, QStringLiteral("good.sh"), "exit 0\n");
        QString why;
        QCOMPARE(RuleCommandRunner::checkProgram(QStringLiteral("  ") + good + QStringLiteral(" "), &why), QFileInfo(good).canonicalFilePath());

        QVERIFY(RuleCommandRunner::checkProgram(QStringLiteral("sh"), &why).isEmpty()); // no PATH search
        QVERIFY(why.contains(QStringLiteral("full path")));
        QVERIFY(RuleCommandRunner::checkProgram(QStringLiteral("./good.sh"), &why).isEmpty());
        QVERIFY(RuleCommandRunner::checkProgram(dir.filePath(QStringLiteral("missing")), &why).isEmpty());
        QVERIFY(why.contains(QStringLiteral("no such file")));
        QVERIFY(RuleCommandRunner::checkProgram(dir.path(), &why).isEmpty()); // a folder
        const QString plain = dir.filePath(QStringLiteral("plain.txt"));
        QFile f(plain);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("not a program");
        f.close();
        QFile::setPermissions(plain, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        QVERIFY(RuleCommandRunner::checkProgram(plain, &why).isEmpty());
        QVERIFY(why.contains(QStringLiteral("executable")));

        RuleCommandRunner::setAllowed(true);
        RuleCommandRunner r;
        QCOMPARE(r.run(ruleFor(QStringLiteral("sh")), {}, QStringLiteral("x")), RuleCommandRunner::Result::BadProgram);
        QCOMPARE(r.run(ruleFor(plain), {}, QStringLiteral("x")), RuleCommandRunner::Result::BadProgram);
        QCOMPARE(r.started(), 0);
    }

    void argumentsAreWordsNotAShellLine()
    {
        QCOMPARE(RuleCommandRunner::splitArgs(QStringLiteral("--a \"two words\" b")),
                 (QStringList{QStringLiteral("--a"), QStringLiteral("two words"), QStringLiteral("b")}));
        // Words only: spaces split, and nothing is expanded or run, so these stay as typed.
        QCOMPARE(RuleCommandRunner::splitArgs(QStringLiteral("$(touch x) ; `id` > y *")),
                 (QStringList{QStringLiteral("$(touch"), QStringLiteral("x)"), QStringLiteral(";"), QStringLiteral("`id`"),
                              QStringLiteral(">"), QStringLiteral("y"), QStringLiteral("*")}));
        QCOMPARE(RuleCommandRunner::splitArgs(QStringLiteral("\"$(touch x); ls\"")), QStringList{QStringLiteral("$(touch x); ls")});
        QVERIFY(RuleCommandRunner::splitArgs(QString()).isEmpty());
    }

    void theMessageIsInTheEnvironmentOnly()
    {
        RuleMessage m;
        m.from = QStringLiteral("Ada <ada@example.org>");
        m.to = QStringLiteral("me@example.com");
        m.subject = QStringLiteral("Hi");
        m.labels = {QStringLiteral("INBOX"), QStringLiteral("Promotions")};
        const QProcessEnvironment env = RuleCommandRunner::environmentFor(m, QStringLiteral("abc123"));
        QCOMPARE(env.value(QStringLiteral("ZMAIL_ID")), QStringLiteral("abc123"));
        QCOMPARE(env.value(QStringLiteral("ZMAIL_FROM")), m.from);
        QCOMPARE(env.value(QStringLiteral("ZMAIL_TO")), m.to);
        QCOMPARE(env.value(QStringLiteral("ZMAIL_SUBJECT")), m.subject);
        QCOMPARE(env.value(QStringLiteral("ZMAIL_LABELS")), QStringLiteral("INBOX\nPromotions"));
        QVERIFY(env.contains(QStringLiteral("PATH"))); // the rest of the environment is inherited

        m.subject = QString(5000, QLatin1Char('x')) + QChar(0) + QStringLiteral("tail");
        const QString clipped = RuleCommandRunner::environmentFor(m, {}).value(QStringLiteral("ZMAIL_SUBJECT"));
        QCOMPARE(clipped.size(), RuleCommandRunner::kMaxFieldChars);
        m.subject = QStringLiteral("a") + QChar(0) + QStringLiteral("b");
        QCOMPARE(RuleCommandRunner::environmentFor(m, {}).value(QStringLiteral("ZMAIL_SUBJECT")), QStringLiteral("ab"));
    }

    void hostileMessageTextStaysText()
    {
        RuleCommandRunner::setAllowed(true);
        QTemporaryDir dir;
        const QString out = dir.filePath(QStringLiteral("out.txt"));
        const QString pwned = dir.filePath(QStringLiteral("pwned"));
        // The script writes what it was given: its first argument, and the subject it sees.
        const QString prog = script(dir, QStringLiteral("p.sh"), "printf '%s|%s' \"$1\" \"$ZMAIL_SUBJECT\" > \"$2\"\n");
        RuleMessage m;
        m.subject = QStringLiteral("$(touch %1); touch %1 `touch %1` && touch %1").arg(pwned);
        RuleCommandRunner r;
        // The out file is the second argument (quoted: its path may have spaces).
        QCOMPARE(r.run(ruleFor(prog, QStringLiteral("\"$(touch %1)\" \"%2\"").arg(pwned, out)), m, QStringLiteral("id")),
                 RuleCommandRunner::Result::Started);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(out) && r.running() == 0, 10000);
        QCOMPARE(QString::fromUtf8(slurp(out)), QStringLiteral("$(touch %1)|%2").arg(pwned, m.subject));
        QVERIFY(!QFile::exists(pwned)); // nothing was run as a command
    }

    void atMostFiveRunAtOnceAndEachIsStopped()
    {
        RuleCommandRunner::setAllowed(true);
        QTemporaryDir dir;
        const QString slow = script(dir, QStringLiteral("slow.sh"), "sleep 60\n");
        RuleCommandRunner r;
        r.setTimeoutMs(1500);
        for (int i = 0; i < RuleCommandRunner::kMaxRunning; ++i) {
            QCOMPARE(r.run(ruleFor(slow), {}, QString::number(i)), RuleCommandRunner::Result::Started);
        }
        QCOMPARE(r.running(), RuleCommandRunner::kMaxRunning);
        QCOMPARE(r.run(ruleFor(slow), {}, QStringLiteral("sixth")), RuleCommandRunner::Result::TooMany);
        QCOMPARE(r.started(), RuleCommandRunner::kMaxRunning); // skipped, not queued
        // The time limit stops them, which frees the slots.
        QTRY_COMPARE_WITH_TIMEOUT(r.running(), 0, 15000);
        QCOMPARE(r.run(ruleFor(slow), {}, QStringLiteral("again")), RuleCommandRunner::Result::Started);
    }

    void aProgramThatFailsToStartIsForgotten()
    {
        RuleCommandRunner::setAllowed(true);
        QTemporaryDir dir;
        // Executable but not runnable (no interpreter line it can use).
        const QString path = dir.filePath(QStringLiteral("broken"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("#!/no/such/interpreter\n");
        f.close();
        QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::ExeOwner | QFileDevice::ExeUser);
        RuleCommandRunner r;
        QCOMPARE(r.run(ruleFor(path), {}, QStringLiteral("x")), RuleCommandRunner::Result::Started);
        QTRY_COMPARE_WITH_TIMEOUT(r.running(), 0, 10000);
    }
};

QTEST_MAIN(TstRuleCommand)
#include "tst_rulecommand.moc"
