#pragma once

#include "Rules.h"

#include <QList>
#include <QObject>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

class QProcess;

namespace zmail {

// A filter's "run a program" action, for new mail only. Built to be safe to
// leave on:
//  - Off unless Settings > Filters > "Let filters run programs" is on. The
//    switch is in QSettings, not in rules.json, so editing or importing a
//    rules file can't turn it on.
//  - No shell. The program must be an absolute path to an executable file
//    (no PATH search), its arguments are the typed words as they stand, and
//    nothing from the message is ever put on the command line.
//  - The message reaches the program only through environment variables
//    (ZMAIL_ID, ZMAIL_FROM, ZMAIL_TO, ZMAIL_SUBJECT, ZMAIL_LABELS), each cut
//    at kMaxFieldChars.
//  - At most kMaxRunning at once (more are skipped, not queued); each is
//    killed after kTimeoutMs; stdin is closed and stdout/stderr are dropped.
// It runs as the user, in their home folder, and can do whatever they can.
class RuleCommandRunner : public QObject
{
    Q_OBJECT

public:
    static constexpr const char *kAllowKey = "filters/allowCommands";
    static constexpr int kMaxRunning = 5;
    static constexpr int kTimeoutMs = 60 * 1000;
    static constexpr int kMaxFieldChars = 2000;

    enum class Result {
        Started,
        NoCommand,  // the rule has none
        NotAllowed, // the switch is off
        BadProgram, // not an absolute path to an executable file
        TooMany,    // kMaxRunning already running
    };

    explicit RuleCommandRunner(QObject *parent = nullptr);
    ~RuleCommandRunner() override;

    static bool allowed();
    static void setAllowed(bool on);

    // The program as an absolute, canonical path if it is an executable file;
    // else empty, and `why` (if given) says what is wrong.
    static QString checkProgram(const QString &program, QString *why = nullptr);
    // The typed arguments split into words by QProcess::splitCommand: spaces
    // separate, double quotes group, and nothing else is interpreted (no $,
    // backticks, globs or redirection; no shell is involved).
    static QStringList splitArgs(const QString &line);
    // The process environment: this one's, plus the ZMAIL_* variables.
    static QProcessEnvironment environmentFor(const RuleMessage &m, const QString &messageId);

    Result run(const Rule &rule, const RuleMessage &m, const QString &messageId);

    int running() const { return int(m_procs.size()); }
    int started() const { return m_started; }
    void setTimeoutMs(int ms) { m_timeoutMs = ms; } // tests

private:
    QList<QProcess *> m_procs;
    int m_started = 0;
    int m_timeoutMs = kTimeoutMs;
};

} // namespace zmail
