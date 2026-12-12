#include "RuleCommand.h"

#include "Log.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>
#include <QTimer>

namespace zmail {

namespace {
QString clip(QString s)
{
    s.remove(QChar(0)); // can't be in an environment variable
    if (s.size() > RuleCommandRunner::kMaxFieldChars) {
        s.truncate(RuleCommandRunner::kMaxFieldChars);
    }
    return s;
}
} // namespace

RuleCommandRunner::RuleCommandRunner(QObject *parent)
    : QObject(parent)
{
}

RuleCommandRunner::~RuleCommandRunner()
{
    m_queue.clear(); // nothing more starts
    for (QProcess *p : std::as_const(m_procs)) {
        p->disconnect(this);
        p->kill();
        p->waitForFinished(500);
    }
}

bool RuleCommandRunner::allowed()
{
    return QSettings().value(QLatin1String(kAllowKey), false).toBool();
}

void RuleCommandRunner::setAllowed(bool on)
{
    QSettings().setValue(QLatin1String(kAllowKey), on);
}

QString RuleCommandRunner::checkProgram(const QString &program, QString *why)
{
    const auto fail = [why](const QString &reason) {
        if (why) {
            *why = reason;
        }
        return QString();
    };
    const QString path = program.trimmed();
    if (path.isEmpty()) {
        return fail(QStringLiteral("no program"));
    }
    if (!QDir::isAbsolutePath(path)) {
        return fail(QStringLiteral("the program must be a full path (starting with /)"));
    }
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile()) {
        return fail(QStringLiteral("no such file"));
    }
    if (!fi.isExecutable()) {
        return fail(QStringLiteral("the file isn't executable"));
    }
    return fi.canonicalFilePath();
}

QStringList RuleCommandRunner::splitArgs(const QString &line)
{
    return QProcess::splitCommand(line);
}

QProcessEnvironment RuleCommandRunner::environmentFor(const RuleMessage &m, const QString &messageId)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("ZMAIL_ID"), clip(messageId));
    env.insert(QStringLiteral("ZMAIL_FROM"), clip(m.from));
    env.insert(QStringLiteral("ZMAIL_TO"), clip(m.to));
    env.insert(QStringLiteral("ZMAIL_SUBJECT"), clip(m.subject));
    env.insert(QStringLiteral("ZMAIL_LABELS"), clip(m.labels.join(QLatin1Char('\n'))));
    return env;
}

RuleCommandRunner::Result RuleCommandRunner::run(const Rule &rule, const RuleMessage &m, const QString &messageId)
{
    if (rule.command.trimmed().isEmpty()) {
        return Result::NoCommand;
    }
    if (!allowed()) {
        return Result::NotAllowed;
    }
    QString why;
    const QString program = checkProgram(rule.command, &why);
    if (program.isEmpty()) {
        qCWarning(lcFilter) << "Filter" << rule.name << "not run:" << why;
        return Result::BadProgram;
    }
    Job job{rule.name, program, splitArgs(rule.commandArgs), environmentFor(m, messageId)};
    if (m_procs.size() < kMaxRunning) {
        start(job);
        return Result::Started;
    }
    if (m_queue.size() >= kMaxQueued) {
        qCWarning(lcFilter) << "Filter" << rule.name << "not run:" << m_queue.size() << "programs already waiting";
        return Result::TooMany;
    }
    m_queue.enqueue(std::move(job));
    return Result::Queued;
}

void RuleCommandRunner::startWaiting()
{
    if (!m_queue.isEmpty() && !allowed()) {
        qCInfo(lcFilter) << "Filter programs turned off; dropping" << m_queue.size() << "waiting";
        m_queue.clear();
        return;
    }
    while (!m_queue.isEmpty() && m_procs.size() < kMaxRunning) {
        start(m_queue.dequeue());
    }
}

void RuleCommandRunner::start(const Job &job)
{
    auto *p = new QProcess(this);
    p->setProgram(job.program);
    p->setArguments(job.args);
    p->setProcessEnvironment(job.env);
    p->setWorkingDirectory(QDir::homePath());
    p->setStandardInputFile(QProcess::nullDevice());
    p->setStandardOutputFile(QProcess::nullDevice());
    p->setStandardErrorFile(QProcess::nullDevice());
    m_procs.append(p);
    ++m_started;
    const auto done = [this, p, name = job.rule, program = job.program](const QString &how) {
        if (!m_procs.removeOne(p)) {
            return; // already handled (an error and a finish can both arrive)
        }
        qCInfo(lcFilter) << "Filter" << name << "ran" << program << "-" << how;
        p->deleteLater();
        startWaiting();
    };
    connect(p, &QProcess::finished, this, [done](int code, QProcess::ExitStatus st) {
        done(st == QProcess::NormalExit ? QStringLiteral("exit %1").arg(code) : QStringLiteral("crashed"));
    });
    connect(p, &QProcess::errorOccurred, this, [done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) {
            done(QStringLiteral("failed to start"));
        }
    });
    QTimer::singleShot(m_timeoutMs, p, [p]() {
        if (p->state() != QProcess::NotRunning) {
            qCWarning(lcFilter) << "Killing a filter program that ran too long";
            p->kill();
        }
    });
    p->start();
}

} // namespace zmail
