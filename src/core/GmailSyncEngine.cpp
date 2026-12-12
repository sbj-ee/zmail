#include "GmailSyncEngine.h"

#include "OffThread.h"

#include <memory>

#include "CalendarInvite.h"
#include "GmailClient.h"
#include "Log.h"
#include "MessageParser.h"

#include <algorithm>
#include <utility>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QTimer>

namespace zmail {

struct HistoryRun
{
    int generation = 0;
    qint64 newestHistoryId = 0;
    QStringList added;           // message ids to fetch
    QSet<QString> addedInbox;    // added with INBOX+UNREAD (candidates for "new mail")
    bool changed = false;
    QStringList labels;          // labels of the messages that changed (their counts did too)
};

namespace {
qint64 monoMs()
{
    static QElapsedTimer t = [] {
        QElapsedTimer e;
        e.start();
        return e;
    }();
    return t.elapsed();
}
const QString kInbox = QStringLiteral("INBOX");

// "1 message" / "5 messages". No translation is loaded, so tr()'s "%n
// message(s)" form showed its "(s)" on screen.
QString countText(const QString &one, const QString &many, int n)
{
    return n == 1 ? one : many.arg(n);
}
} // namespace

GmailSyncEngine::GmailSyncEngine(GmailClient *api, MailCache *cache, QObject *parent)
    : SyncEngine(parent)
    , m_api(api)
    , m_cache(cache)
    , m_poll(new QTimer(this))
    , m_labelsRefreshSoon(new QTimer(this))
{
    m_poll->setInterval(15000);
    connect(m_poll, &QTimer::timeout, this, [this] { pollNow(true); });
    m_labelsRefreshSoon->setSingleShot(true);
    m_labelsRefreshSoon->setInterval(kLabelRefreshSoonMs);
    connect(m_labelsRefreshSoon, &QTimer::timeout, this, [this] {
        if (!m_running) {
            return;
        }
        const QSet<QString> dirty = std::exchange(m_countsDirty, {});
        if (!dirty.isEmpty() && dirty.size() <= kTargetedCountLabels) {
            refreshCounts(dirty); // just the folders that changed
        } else {
            refreshLabels(); // one under way? it runs again when that finishes
        }
    });
}

GmailSyncEngine::~GmailSyncEngine() = default;

void GmailSyncEngine::setPollInterval(int ms)
{
    m_poll->setInterval(ms);
}

void GmailSyncEngine::markBusy(bool b)
{
    if (m_busy != b) {
        m_busy = b;
        emit busyChanged(b);
    }
}

void GmailSyncEngine::setBusy(bool b, const QString &status)
{
    markBusy(b);
    if (!status.isEmpty()) {
        emit statusChanged(status);
    }
    if (!b) {
        emit idle();
    }
}

void GmailSyncEngine::reportError(const ApiError &e, const QString &what)
{
    const QString msg = tr("%1 failed: %2").arg(what, e.message.isEmpty() ? QString::number(e.httpStatus) : e.message);
    qCWarning(lcSync) << what << "failed with HTTP" << e.httpStatus << e.reason;
    emit syncError(msg);
    emit statusChanged(msg);
}

void GmailSyncEngine::start()
{
    m_running = true;
    m_poll->start();
    if (m_cache->historyId() == 0 || m_cache->count(kInbox) == 0) {
        fullSync(tr("first sync"));
    } else {
        refreshLabels([this] { pollNow(true); });
    }
    prunePurged();
}

void GmailSyncEngine::stop()
{
    m_running = false;
    ++m_generation;
    m_poll->stop();
    m_labelsRefreshSoon->stop();
    m_fetchQueue.clear();
    m_loadAllLabel.clear();
    m_loadingLabels.clear(); // their callbacks are dropped with the old generation
    markBusy(false);
    m_labelsRefreshing = false;
    m_labelsRefreshAgain = false;
    if (m_junk) {
        finishJunk(m_junk, tr("Stopped: the account was closed."));
    }
}

void GmailSyncEngine::touchCounts(const QStringList &labelIds)
{
    for (const QString &id : labelIds) {
        if (!id.isEmpty()) {
            m_countsDirty.insert(id);
        }
    }
    if (m_running && !m_countsDirty.isEmpty()) {
        m_labelsRefreshSoon->start();
    }
}

void GmailSyncEngine::refreshMailboxTotal()
{
    if (std::exchange(m_mailboxTotalFresh, false)) {
        return;
    }
    const int gen = m_generation;
    m_api->getProfile([this, gen](const QJsonObject &profile, const ApiError &err) {
        if (gen != m_generation || err.isError || !profile.contains(QStringLiteral("messagesTotal"))) {
            return; // the count stays as it was; the next refresh tries again
        }
        const int total = profile.value(QStringLiteral("messagesTotal")).toInt();
        if (total != m_cache->mailboxTotal()) {
            m_cache->setMailboxTotal(total);
            emit countsChanged();
        }
    });
}

void GmailSyncEngine::refreshCounts(const QSet<QString> &labelIds)
{
    refreshMailboxTotal(); // a folder's count changed: All Mail's may have too
    const int gen = m_generation;
    auto left = std::make_shared<int>(int(labelIds.size()));
    for (const QString &id : labelIds) {
        m_api->getLabel(id, [this, gen, id, left](const QJsonObject &json, const ApiError &err) {
            if (gen != m_generation) {
                return;
            }
            if (!err.isError && json.contains(QStringLiteral("messagesTotal"))) {
                const int total = json.value(QStringLiteral("messagesTotal")).toInt();
                m_cache->setLabelCounts(id, total, json.value(QStringLiteral("messagesUnread")).toInt());
                // Gmail erases old Trash by itself; if the emptied set now
                // outnumbers what is left, it holds mail that is gone.
                if (id == QLatin1String("TRASH")
                    && total - int(m_cache->purged().size()) < m_cache->unpurgedTrash()
                    && (m_lastPruneMs == 0 || monoMs() - m_lastPruneMs > kPruneMinIntervalMs)) {
                    prunePurged();
                }
            }
            if (--*left == 0) {
                emit countsChanged();
            }
        });
    }
}

void GmailSyncEngine::refreshLabels(std::function<void()> then, bool force)
{
    const int gen = m_generation;
    if (!force && m_lastLabelsRefreshMs != 0
        && monoMs() - m_lastLabelsRefreshMs < kLabelRefreshMinIntervalMs) {
        if (then) {
            then();
        }
        return;
    }
    // Coalesce overlapping refreshes (startup + history can race). A forced
    // one follows a change the running refresh may have listed too early
    // (folder created / renamed / deleted, a move), so it runs again after.
    if (m_labelsRefreshing) {
        if (force) {
            m_labelsRefreshAgain = true;
        }
        if (then) {
            then();
        }
        return;
    }
    m_labelsRefreshing = true;
    m_lastLabelsRefreshMs = monoMs();

    // labels.list returns id/name/type/color only on real Gmail. Message
    // counts (messagesTotal / messagesUnread) require labels.get per label.
    // Fetch counts with low concurrency (kLabelGetConcurrency) so we never
    // enqueue an N-wide parallel flood into the client — that storm + 429
    // retries busy-spun the UI thread on vertex.
    m_api->listLabels([this, gen, then](const QJsonObject &json, const ApiError &err) {
        auto finishRefresh = [this, gen, then] {
            if (gen == m_generation) {
                m_labelsRefreshing = false;
            }
            if (then) {
                then();
            }
            if (gen == m_generation && std::exchange(m_labelsRefreshAgain, false)) {
                QTimer::singleShot(0, this, [this] {
                    if (m_running) {
                        refreshLabels();
                    }
                });
            }
        };
        if (gen != m_generation) {
            return;
        }
        if (err.isError) {
            reportError(err, tr("Listing labels"));
            finishRefresh();
            return;
        }
        refreshMailboxTotal();
        auto labels = std::make_shared<QList<CachedLabel>>();
        for (const auto &v : json.value(QStringLiteral("labels")).toArray()) {
            const QJsonObject o = v.toObject();
            CachedLabel l;
            l.id = o.value(QStringLiteral("id")).toString();
            l.name = o.value(QStringLiteral("name")).toString();
            l.type = o.value(QStringLiteral("type")).toString();
            // Prefer any counts the list happened to include (mock / future API).
            l.unread = o.value(QStringLiteral("messagesUnread")).toInt();
            l.total = o.value(QStringLiteral("messagesTotal")).toInt();
            l.color = o.value(QStringLiteral("color")).toObject().value(QStringLiteral("backgroundColor")).toString();
            if (!l.id.isEmpty()) {
                labels->append(l);
            }
        }
        if (labels->isEmpty()) {
            m_cache->replaceLabels(*labels);
            emit labelsChanged();
            finishRefresh();
            return;
        }

        // Publish names/colors immediately; counts fill in as gets complete.
        m_cache->replaceLabels(*labels);
        emit labelsChanged();

        auto next = std::make_shared<int>(0);
        auto inFlight = std::make_shared<int>(0);
        auto completed = std::make_shared<int>(0);
        const int total = labels->size();
        auto pumpGets = std::make_shared<std::function<void()>>();
        // Weak: a function that owned itself would never be freed. The
        // callbacks of the gets in flight keep it alive.
        const std::weak_ptr<std::function<void()>> weakPump = pumpGets;
        *pumpGets = [this, gen, labels, next, inFlight, completed, total, finishRefresh, weakPump]() {
            const auto pumpGets = weakPump.lock();
            if (!pumpGets || gen != m_generation) {
                return;
            }
            while (*inFlight < kLabelGetConcurrency && *next < total) {
                const int i = (*next)++;
                ++(*inFlight);
                const QString id = labels->at(i).id;
                m_api->getLabel(id, [this, gen, labels, i, inFlight, completed, total, finishRefresh,
                                     pumpGets](const QJsonObject &o, const ApiError &getErr) {
                    if (gen != m_generation) {
                        return;
                    }
                    if (!getErr.isError) {
                        CachedLabel &l = (*labels)[i];
                        l.unread = o.value(QStringLiteral("messagesUnread")).toInt();
                        l.total = o.value(QStringLiteral("messagesTotal")).toInt();
                        const QString color = o.value(QStringLiteral("color"))
                                                  .toObject()
                                                  .value(QStringLiteral("backgroundColor"))
                                                  .toString();
                        if (!color.isEmpty()) {
                            l.color = color;
                        }
                        if (!o.value(QStringLiteral("name")).toString().isEmpty()) {
                            l.name = o.value(QStringLiteral("name")).toString();
                        }
                        if (!o.value(QStringLiteral("type")).toString().isEmpty()) {
                            l.type = o.value(QStringLiteral("type")).toString();
                        }
                    }
                    // A single get failure leaves that label's counts at the list
                    // values (usually 0); the rest of the tree still refreshes.
                    --(*inFlight);
                    ++(*completed);
                    if (*completed == total) {
                        m_cache->replaceLabels(*labels);
                        emit labelsChanged();
                        finishRefresh();
                        return;
                    }
                    (*pumpGets)();
                });
            }
        };
        (*pumpGets)();
    });
}

void GmailSyncEngine::fullSync(const QString &reason)
{
    ++m_fullSyncs;
    ++m_generation;
    m_labelsRefreshing = false;
    m_labelsRefreshAgain = false;
    const int gen = m_generation;
    m_fetchQueue.clear();
    m_loadingLabels.clear(); // their callbacks are dropped with the old generation
    setBusy(true, tr("Syncing Inbox (%1)\u2026").arg(reason));
    qCInfo(lcSync) << "Full sync:" << reason;
    m_api->getProfile([this, gen](const QJsonObject &profile, const ApiError &err) {
        if (gen != m_generation) {
            return;
        }
        if (err.isError) {
            reportError(err, tr("Reading the Gmail profile"));
            setBusy(false);
            return;
        }
        // Take historyId *before* listing so nothing between is missed.
        const qint64 startHistory = profile.value(QStringLiteral("historyId")).toString().toLongLong();
        if (profile.contains(QStringLiteral("messagesTotal"))) {
            m_cache->setMailboxTotal(profile.value(QStringLiteral("messagesTotal")).toInt());
            m_mailboxTotalFresh = true;
        }
        // Snoozes are local-only: keep their rows (and messages) across the wipe.
        m_cache->clearMessages(/*keepSnoozed=*/true);
        m_cache->setMeta(QStringLiteral("pageToken:") + kInbox, {});
        m_cache->setMeta(QStringLiteral("synced:") + kInbox, {});
        emit messagesChanged();
        refreshLabels([this, gen, startHistory] {
            if (gen != m_generation) {
                return;
            }
            listPage(kInbox, {}, m_initialCount, [this, gen, startHistory](bool ok) {
                if (gen != m_generation) {
                    return;
                }
                if (!ok) {
                    setBusy(false);
                    return;
                }
                // Snoozed mail has left INBOX, so the listing above didn't see
                // it: refresh the kept rows (a 404 drops the row and its snooze).
                QStringList snoozed;
                for (const MailCache::SnoozeRow &row : m_cache->snoozes(false)) {
                    snoozed.append(row.messageId);
                }
                fetchMetadata(snoozed, [this, gen, startHistory](bool) {
                    if (gen != m_generation) {
                        return;
                    }
                    m_cache->setHistoryId(startHistory);
                    m_lastPollMs = monoMs();
                    emit messagesChanged();
                    setBusy(false, countText(tr("Inbox synced: 1 message"), tr("Inbox synced: %1 messages"), m_cache->count(kInbox)));
                    // Anything that changed while we were listing comes in via history.
                    QTimer::singleShot(0, this, [this] { pollNow(true); });
                }, /*force=*/true);
            });
        });
    });
}

void GmailSyncEngine::listPage(const QString &labelId, const QString &pageToken, int remaining,
                          std::function<void(bool)> done)
{
    const int gen = m_generation;
    const int n = std::min(500, std::max(1, remaining));
    // All mail: no label at all, which Gmail answers with everything but
    // Trash and Spam.
    const QStringList labels = labelId == QLatin1String(kAllMailLabel) ? QStringList() : QStringList{labelId};
    m_api->listMessages(labels, n, pageToken,
                        [this, gen, labelId, remaining, done](const QJsonObject &json, const ApiError &err) {
        if (gen != m_generation) {
            return;
        }
        if (err.isError) {
            reportError(err, tr("Listing %1").arg(labelId));
            done(false);
            return;
        }
        // What Empty Trash removed is never shown: don't download it. (With
        // thousands in Gmail's Trash, paging through them all took minutes.)
        const QSet<QString> purged = labelId == QLatin1String("TRASH") ? m_cache->purged() : QSet<QString>();
        QStringList ids;
        for (const auto &v : json.value(QStringLiteral("messages")).toArray()) {
            const QString id = v.toObject().value(QStringLiteral("id")).toString();
            if (!purged.contains(id)) {
                ids.append(id);
            }
        }
        const QString next = json.value(QStringLiteral("nextPageToken")).toString();
        m_cache->setMeta(QStringLiteral("pageToken:") + labelId, next.isEmpty() ? QStringLiteral("-") : next);
        m_cache->setMeta(QStringLiteral("synced:") + labelId, QStringLiteral("1"));
        const int left = remaining - int(ids.size());
        fetchMetadata(ids, [this, gen, labelId, next, left, done](bool) {
            if (gen != m_generation) {
                return;
            }
            emit messagesChanged();
            if (!next.isEmpty() && left > 0) {
                listPage(labelId, next, left, done);
            } else {
                done(true);
            }
        });
    });
}

bool GmailSyncEngine::hasMore(const QString &labelId) const
{
    return m_cache->meta(QStringLiteral("pageToken:") + labelId) != QLatin1String("-");
}

void GmailSyncEngine::fetchMore(const QString &labelId)
{
    if (!m_running || m_loadingLabels.contains(labelId)) {
        return;
    }
    const QString token = m_cache->meta(QStringLiteral("pageToken:") + labelId);
    if (token == QLatin1String("-")) {
        return;
    }
    m_loadingLabels.insert(labelId);
    emit statusChanged(tr("Loading more\u2026"));
    listPage(labelId, token, m_pageSize, [this, labelId, token](bool ok) {
        if (!ok && !token.isEmpty() && m_running) {
            // A saved page token Gmail no longer takes (they expire): start
            // the folder's listing again; what is cached already is skipped.
            m_cache->setMeta(QStringLiteral("pageToken:") + labelId, {});
            listPage(labelId, {}, m_pageSize, [this, labelId](bool) {
                m_loadingLabels.remove(labelId);
                emit statusChanged(countText(tr("1 message cached"), tr("%1 messages cached"), m_cache->count()));
            });
            return;
        }
        m_loadingLabels.remove(labelId);
        emit statusChanged(countText(tr("1 message cached"), tr("%1 messages cached"), m_cache->count()));
    });
}

void GmailSyncEngine::loadAll(const QString &labelId, const QString &displayName)
{
    if (!m_running || labelId.isEmpty() || !m_loadAllLabel.isEmpty()) {
        return; // one at a time
    }
    m_loadAllLabel = labelId;
    m_loadAllName = displayName.isEmpty() ? labelId : displayName;
    m_loadAllStop = false;
    if (m_cache->meta(QStringLiteral("synced:") + labelId) != QLatin1String("1")) {
        m_cache->setMeta(QStringLiteral("pageToken:") + labelId, {}); // never listed: from the top
    }
    loadAllStep(false);
}

void GmailSyncEngine::stopLoadAll()
{
    m_loadAllStop = true; // takes effect when the page in flight lands
}

void GmailSyncEngine::loadAllStep(bool retried)
{
    const QString labelId = m_loadAllLabel;
    const auto finish = [this, labelId](bool complete) {
        m_loadAllLabel.clear();
        m_loadingLabels.remove(labelId);
        const int loaded = m_cache->count(labelId);
        emit statusChanged(complete ? tr("Loaded all of %1: %2 messages").arg(m_loadAllName).arg(loaded)
                                    : tr("%1: %2 messages loaded").arg(m_loadAllName).arg(loaded));
        emit loadAllFinished(labelId, loaded, complete);
    };
    if (!m_running || labelId.isEmpty()) {
        m_loadAllLabel.clear();
        return;
    }
    const QString token = m_cache->meta(QStringLiteral("pageToken:") + labelId);
    if (token == QLatin1String("-")) {
        finish(true);
        return;
    }
    if (m_loadAllStop) {
        finish(false);
        return;
    }
    m_loadingLabels.insert(labelId); // scrolling doesn't start a second fetch of the same pages
    emit statusChanged(tr("Loading all of %1\u2026 %2 so far").arg(m_loadAllName).arg(m_cache->count(labelId)));
    const int gen = m_generation;
    listPage(labelId, token, 500, [this, gen, labelId, token, retried, finish](bool ok) {
        if (gen != m_generation || m_loadAllLabel != labelId) {
            return;
        }
        if (!ok) {
            if (!token.isEmpty() && !retried) {
                // A saved page token Gmail no longer takes: start the listing
                // again (what is cached already is not fetched twice).
                m_cache->setMeta(QStringLiteral("pageToken:") + labelId, {});
                loadAllStep(true);
            } else {
                finish(false);
            }
            return;
        }
        loadAllStep(false);
    });
}

void GmailSyncEngine::ensureLabel(const QString &labelId)
{
    if (!m_running || labelId.isEmpty() || m_cache->meta(QStringLiteral("synced:") + labelId) == QLatin1String("1") ||
        m_loadingLabels.contains(labelId)) {
        return;
    }
    m_loadingLabels.insert(labelId);
    listPage(labelId, {}, m_pageSize, [this, labelId](bool) { m_loadingLabels.remove(labelId); });
}

void GmailSyncEngine::fetchMetadata(const QStringList &ids, std::function<void(bool)> done, bool force)
{
    QStringList todo;
    for (const QString &id : ids) {
        if (force || !m_cache->contains(id)) {
            todo.append(id);
        }
    }
    if (todo.isEmpty()) {
        done(true);
        return;
    }
    auto pending = std::make_shared<int>(int(todo.size()));
    auto failed = std::make_shared<int>(0);
    for (const QString &id : todo) {
        m_fetchQueue.append({id, pending, failed, done});
    }
    drain();
}

void GmailSyncEngine::drain()
{
    while (m_inFlight < m_maxInFlight && !m_fetchQueue.isEmpty()) {
        Fetch f = m_fetchQueue.takeFirst();
        ++m_inFlight;
        const int gen = m_generation;
        m_api->getMessageMetadata(f.id, [this, f, gen](const QJsonObject &json, const ApiError &err) {
            --m_inFlight;
            if (gen != m_generation) {
                drain();
                return;
            }
            if (!err.isError) {
                m_cache->upsert(MessageParser::fromMetadata(json));
            } else if (err.httpStatus == 404) {
                m_cache->remove(f.id); // deleted meanwhile (a forced refresh may still hold the row)
            } else {
                ++*f.failed;
                reportError(err, tr("Fetching a message"));
            }
            if (--*f.pending == 0) {
                f.done(*f.failed == 0);
            } else if (*f.pending % 50 == 0) {
                emit messagesChanged();
            }
            drain();
        });
    }
}

void GmailSyncEngine::pollNow(bool force)
{
    if (!m_running || m_busy) {
        return;
    }
    if (!force && monoMs() - m_lastPollMs < 5000) {
        return;
    }
    const qint64 start = m_cache->historyId();
    if (start == 0) {
        fullSync(tr("no history id"));
        return;
    }
    m_lastPollMs = monoMs();
    markBusy(true);
    auto run = std::make_shared<HistoryRun>();
    run->generation = m_generation;
    run->newestHistoryId = start;
    historyPage(start, {}, run);
}

void GmailSyncEngine::historyPage(qint64 start, const QString &pageToken, std::shared_ptr<HistoryRun> run)
{
    m_api->listHistory(QString::number(start), pageToken, [this, start, run](const QJsonObject &json, const ApiError &err) {
        if (run->generation != m_generation) {
            return;
        }
        if (err.isError) {
            markBusy(false);
            if (err.httpStatus == 404) {
                // startHistoryId is too old (Gmail keeps roughly a week): start over.
                const QString reason = tr("history too old");
                emit fullResyncStarted(reason);
                fullSync(reason);
                return;
            }
            reportError(err, tr("Checking for new mail"));
            setBusy(false);
            return;
        }
        const MailCache::Batch batch(*m_cache); // one commit per history page
        for (const auto &hv : json.value(QStringLiteral("history")).toArray()) {
            const QJsonObject h = hv.toObject();
            for (const auto &a : h.value(QStringLiteral("messagesAdded")).toArray()) {
                const QJsonObject msg = a.toObject().value(QStringLiteral("message")).toObject();
                const QString id = msg.value(QStringLiteral("id")).toString();
                const QStringList labels = labelIds(msg);
                run->labels += labels;
                if (!run->added.contains(id)) {
                    run->added.append(id);
                }
                if (labels.contains(kInbox) && labels.contains(QStringLiteral("UNREAD")) &&
                    !labels.contains(QStringLiteral("DRAFT")) && !labels.contains(QStringLiteral("SENT"))) {
                    run->addedInbox.insert(id);
                }
                run->changed = true;
            }
            for (const auto &d : h.value(QStringLiteral("messagesDeleted")).toArray()) {
                const QJsonObject msg = d.toObject().value(QStringLiteral("message")).toObject();
                const QString id = msg.value(QStringLiteral("id")).toString();
                // Its folders lose a message (a sent draft leaves Drafts this
                // way): the counts drop now, and Gmail confirms them.
                run->labels += m_cache->summary(id).labels + labelIds(msg);
                m_cache->setLabels(id, {});
                m_cache->remove(id);
                run->added.removeAll(id);
                run->addedInbox.remove(id);
                run->changed = true;
            }
            for (const char *key : {"labelsAdded", "labelsRemoved"}) {
                const bool adding = qstrcmp(key, "labelsAdded") == 0;
                for (const auto &lv : h.value(QLatin1String(key)).toArray()) {
                    const QJsonObject lo = lv.toObject();
                    const QString id = lo.value(QStringLiteral("message")).toObject().value(QStringLiteral("id")).toString();
                    const QStringList ids = labelIds(lo);
                    run->labels += ids;
                    run->labels += labelIds(lo.value(QStringLiteral("message")).toObject()); // unread counts of where it sits
                    if (adding) {
                        m_cache->modifyLabels(id, ids, {});
                    } else {
                        m_cache->modifyLabels(id, {}, ids);
                        if (ids.contains(QStringLiteral("UNREAD")) || ids.contains(kInbox)) {
                            run->addedInbox.remove(id);
                        }
                    }
                    run->changed = true;
                }
            }
        }
        run->newestHistoryId =
            std::max(run->newestHistoryId, json.value(QStringLiteral("historyId")).toString().toLongLong());
        const QString next = json.value(QStringLiteral("nextPageToken")).toString();
        if (!next.isEmpty()) {
            historyPage(start, next, run);
        } else {
            finishHistory(run);
        }
    });
}

void GmailSyncEngine::finishHistory(std::shared_ptr<HistoryRun> run)
{
    QStringList fresh;
    for (const QString &id : run->added) {
        if (run->addedInbox.contains(id) && !m_cache->contains(id)) {
            fresh.append(id);
        }
    }
    fetchMetadata(run->added, [this, run, fresh](bool ok) {
        if (run->generation != m_generation) {
            return;
        }
        if (ok) {
            m_cache->setHistoryId(run->newestHistoryId);
        } else {
            // Leave historyId where it was: the next poll replays this range
            // and fetches what's still missing (everything else is idempotent).
            qCWarning(lcSync) << "History poll incomplete; will replay from" << m_cache->historyId();
        }
        auto finish = [this, run, fresh] {
            markBusy(false);
            if (run->changed) {
                emit messagesChanged();
                run->labels.removeDuplicates();
                touchCounts(run->labels); // what changed elsewhere: those folders' counts, now
            }
            QStringList stillNew;
            for (const QString &id : fresh) {
                const CachedMessage m = m_cache->summary(id);
                if (m.labels.contains(kInbox) && m.unread()) {
                    stillNew.append(id);
                }
            }
            if (!stillNew.isEmpty()) {
                qCInfo(lcSync) << stillNew.size() << "new INBOX message(s)";
                emit newMail(stillNew);
            }
            emit idle();
        };
        if (run->changed) {
            // Debounced: history polls must not re-stampede labels.get for every
            // tiny change (that was a major source of 429 storms on vertex).
            refreshLabels(finish, /*force=*/false);
        } else {
            finish();
        }
    });
}

void GmailSyncEngine::fetchBody(const QString &id, MessageCb cb)
{
    const CachedMessage cached = m_cache->message(id);
    // Bodies cached by 0.2.0 lack Message-ID/References; refetch for replies.
    const bool usable = cached.hasBody && !cached.messageIdHeader.isEmpty();
    // ...and ones cached before 0.6.19 were stored without what the message
    // says about unsubscribing or a calendar invitation.
    if (usable && cached.extrasVersion >= MailCache::kExtrasVersion) {
        cb(cached, {});
        return;
    }
    m_api->getMessageFull(id, [this, id, cb, usable](const QJsonObject &json, const ApiError &err) {
        if (err.isError) {
            // A body that is already here is still the message: show it.
            cb(m_cache->message(id), usable ? QString()
                                            : (err.message.isEmpty() ? tr("HTTP %1").arg(err.httpStatus) : err.message));
            return;
        }
        // The MIME walk and base64url decoding of a large message run on the
        // thread pool; the cache is written back on this thread.
        const qsizetype size = json.value(QStringLiteral("sizeEstimate")).toVariant().toLongLong();
        auto parse = [json]() {
            Parsed p{MessageParser::fromMetadata(json), MessageParser::bodyFromFull(json)};
            p.meta.hasAttachment = !p.body.attachments.isEmpty();
            return p;
        };
        offthread::run(this, offthread::isLarge(size), std::move(parse), [this, id, cb](const Parsed &p) {
            stored(id, p.meta, p.body, cb);
        });
    });
}

void GmailSyncEngine::stored(const QString &id, const CachedMessage &meta, const MessageParser::Body &body, MessageCb cb)
{
    {
        auto store = [this, id, cb, meta, body](const QString &calendar) {
            {
                const MailCache::Batch batch(*m_cache);
                m_cache->upsert(meta);
                m_cache->setBody(id, body.text, body.html, body.attachments,
                                 {body.listUnsubscribe, body.listUnsubscribePost, calendar, body.authResults});
            }
            cb(m_cache->message(id), {});
        };
        if (!body.calendar.isEmpty() || body.calendarAttachmentId.isEmpty() ||
            body.calendarAttachmentSize > CalendarInvite::kMaxBytes) {
            store(body.calendar);
            return;
        }
        // An .ics sent as a file: Gmail hands attachments over separately.
        m_api->getAttachment(id, body.calendarAttachmentId, [store](const QJsonObject &att, const ApiError &attErr) {
            const QByteArray raw = attErr.isError ? QByteArray()
                                                  : MessageParser::decodeBase64Url(att.value(QStringLiteral("data")).toString());
            store(QString::fromUtf8(raw).left(CalendarInvite::kMaxBytes));
        });
    }
}

void GmailSyncEngine::fetchFull(const QString &id, FullCb cb)
{
    m_api->getMessageFull(id, [cb](const QJsonObject &json, const ApiError &err) {
        cb(json, err.isError ? (err.message.isEmpty() ? tr("HTTP %1").arg(err.httpStatus) : err.message) : QString());
    });
}

QStringList GmailSyncEngine::labelIds(const QJsonObject &message)
{
    QStringList labels;
    for (const auto &l : message.value(QStringLiteral("labelIds")).toArray()) {
        labels.append(l.toString());
    }
    return labels;
}

void GmailSyncEngine::modifyOptimistic(const QString &id, const QStringList &add, const QStringList &remove,
                                  const QString &what, std::function<void(const ApiError &)> after, bool announce)
{
    // What this edit really changes, so a refusal undoes exactly that and
    // keeps any label change that arrived (history, another edit) meanwhile.
    const QStringList before = m_cache->summary(id).labels;
    QStringList added, removed;
    for (const QString &a : add) {
        if (!before.contains(a) && !added.contains(a)) {
            added.append(a);
        }
    }
    for (const QString &r : remove) {
        if (before.contains(r) && !removed.contains(r)) {
            removed.append(r);
        }
    }
    m_cache->modifyLabels(id, add, remove);
    if (announce) {
        emit messagesChanged();
    }
    m_api->modifyLabels(id, add, remove,
                        [this, id, added, removed, what, after, announce](const QJsonObject &json, const ApiError &err) {
        if (err.isError) {
            m_cache->modifyLabels(id, removed, added);
            reportError(err, what);
            if (after) {
                after(err);
            }
            emit messagesChanged();
            return;
        }
        const QStringList labels = labelIds(json);
        if (!labels.isEmpty()) {
            m_cache->setLabels(id, labels);
            if (announce) {
                emit messagesChanged();
            }
        }
        // Gmail's own counts for what this touched: the labels changed, and
        // (a read or unread message changes the unread count of each) the
        // labels it is in.
        touchCounts(added + removed + labels);
        if (after) {
            after(err);
        }
    });
}

void GmailSyncEngine::markRead(const QString &id)
{
    if (!m_cache->summary(id).unread()) {
        return;
    }
    // Quiet: the list already shows it read (messages.modify removeLabelIds: ["UNREAD"]).
    modifyOptimistic(id, {}, {QStringLiteral("UNREAD")}, tr("Marking as read"), {}, /*announce=*/false);
}

void GmailSyncEngine::markJunk(const QString &id)
{
    const CachedMessage m = m_cache->summary(id);
    if (m.id.isEmpty() || m.labels.contains(QStringLiteral("SPAM"))) {
        return;
    }
    modifyOptimistic(id, {QStringLiteral("SPAM")}, {QStringLiteral("INBOX")}, tr("Marking as Junk"));
}

void GmailSyncEngine::markNotJunk(const QString &id)
{
    const CachedMessage m = m_cache->summary(id);
    if (m.id.isEmpty() || !m.labels.contains(QStringLiteral("SPAM"))) {
        return;
    }
    modifyOptimistic(id, {QStringLiteral("INBOX")}, {QStringLiteral("SPAM")}, tr("Marking as Not Junk"));
}

void GmailSyncEngine::snooze(const QString &id, qint64 wakeMs)
{
    const CachedMessage m = m_cache->summary(id);
    if (m.id.isEmpty() || wakeMs <= 0) {
        return;
    }
    const bool hadInbox = m.labels.contains(QStringLiteral("INBOX"));
    m_cache->setSnooze(id, wakeMs, hadInbox);
    if (!hadInbox) {
        emit messagesChanged();
        return;
    }
    modifyOptimistic(id, {}, {QStringLiteral("INBOX")}, tr("Snoozing"), [this, id](const ApiError &err) {
        if (err.isError) {
            m_cache->clearSnooze(id); // INBOX is back, so the user still sees it
        }
    });
}

void GmailSyncEngine::unsnooze(const QString &id)
{
    const auto row = m_cache->snooze(id);
    if (row.messageId.isEmpty()) {
        return;
    }
    const bool restore = row.hadInbox || row.wakeMs > 0;
    m_cache->clearSnooze(id);
    if (!restore || m_cache->summary(id).labels.contains(QStringLiteral("INBOX"))) {
        emit messagesChanged();
        return;
    }
    modifyOptimistic(id, {QStringLiteral("INBOX")}, {}, tr("Unsnoozing"));
}

int GmailSyncEngine::wakeDue(qint64 nowMs)
{
    if (nowMs <= 0) {
        nowMs = QDateTime::currentMSecsSinceEpoch();
    }
    const QStringList due = m_cache->dueSnoozes(nowMs);
    if (due.isEmpty()) {
        return 0;
    }
    for (const QString &id : due) {
        const auto row = m_cache->snooze(id);
        if (m_cache->summary(id).labels.contains(QStringLiteral("TRASH"))) {
            m_cache->clearSnooze(id); // deleted while snoozed: stays in Trash
            continue;
        }
        m_cache->markSnoozeWoke(id);
        if (row.hadInbox && !m_cache->summary(id).labels.contains(QStringLiteral("INBOX"))) {
            modifyOptimistic(id, {QStringLiteral("INBOX")}, {}, tr("Waking a snoozed message"),
                             [this, id, row](const ApiError &err) {
                if (!err.isError) {
                    return;
                }
                if (err.httpStatus == 404) {
                    m_cache->remove(id); // deleted elsewhere while it was snoozed
                } else {
                    // Gmail still has it out of INBOX: stay snoozed and due, so
                    // the next wake check tries again.
                    m_cache->setSnooze(id, row.wakeMs, row.hadInbox);
                }
            });
        }
    }
    emit messagesChanged();
    emit snoozesWoke(due);
    return due.size();
}

QStringList GmailSyncEngine::userLabels(const QStringList &labels) const
{
    QStringList out;
    for (const CachedLabel &l : m_cache->labels()) {
        if (l.type == QLatin1String("user") && labels.contains(l.id)) {
            out.append(l.id);
        }
    }
    return out;
}

void GmailSyncEngine::trash(const QString &id)
{
    const CachedMessage m = m_cache->summary(id);
    if (m.id.isEmpty()) {
        return;
    }
    const QStringList before = m.labels;
    m_labelsBeforeTrash.insert(id, before);
    m_trashInFlight.insert(id);
    // Out of the Inbox and out of its folder: a message is in one place,
    // and Trash is one.
    m_cache->modifyLabels(id, {QStringLiteral("TRASH")}, QStringList{QStringLiteral("INBOX")} + userLabels(before)); // optimistic
    emit messagesChanged();
    m_api->trashMessage(id, [this, id, before](const QJsonObject &json, const ApiError &err) {
        if (err.isError) {
            m_trashInFlight.remove(id);
            const bool undone = m_untrashQueued.remove(id); // Undo pressed before Gmail answered
            m_cache->setLabels(id, before);
            m_labelsBeforeTrash.remove(id);
            if (!undone) {
                reportError(err, tr("Moving to Trash"));
                emit trashFailed(id, err.message);
            }
            emit messagesChanged();
            return;
        }
        // The trash is "in flight" until the labels are off too, so an Undo
        // can't cross with that second call.
        const auto finish = [this, id, before](const QJsonObject &trashed) {
            m_trashInFlight.remove(id);
            if (m_untrashQueued.remove(id)) { // Undo pressed before Gmail answered
                sendUntrash(id, before, trashed);
                return;
            }
            emit trashSucceeded(id);
            const QStringList labels = labelIds(trashed);
            if (!labels.isEmpty()) {
                m_cache->setLabels(id, labels);
                emit messagesChanged();
            }
            // The counts moved with the row; have Gmail confirm the ones this
            // touched, so a count that slipped doesn't wait for a history poll.
            touchCounts(QStringList{QStringLiteral("TRASH")} + (before.contains(kInbox) ? QStringList{kInbox} : QStringList())
                        + userLabels(before));
        };
        const QStringList folders = userLabels(labelIds(json));
        if (folders.isEmpty() || m_untrashQueued.contains(id)) {
            finish(json);
            return;
        }
        m_api->modifyLabels(id, {}, folders, [this, json, finish](const QJsonObject &json2, const ApiError &err2) {
            if (err2.isError) {
                reportError(err2, tr("Moving to Trash")); // trashed, but still labelled
                finish(json);
            } else {
                finish(json2);
            }
            if (!err2.isError) {
                m_labelsRefreshSoon->start(); // the folder's count
            }
        });
    });
}

void GmailSyncEngine::trashMany(const QStringList &idsIn)
{
    if (!m_running) {
        return;
    }
    QStringList folders{kInbox};
    for (const CachedLabel &l : m_cache->labels()) {
        if (l.type == QLatin1String("user")) {
            folders.append(l.id);
        }
    }
    QStringList ids;
    {
        const MailCache::Batch batch(*m_cache);
        for (const QString &id : idsIn) {
            const CachedMessage m = m_cache->summary(id);
            if (m.id.isEmpty() || m.labels.contains(QStringLiteral("TRASH"))) {
                continue;
            }
            m_labelsBeforeTrash.insert(id, m.labels); // for untrash()
            m_cache->modifyLabels(id, {QStringLiteral("TRASH")}, folders); // optimistic
            ids.append(id);
        }
    }
    emit messagesChanged();
    const int gen = m_generation;
    // batchModify takes 1000 messages and 100 labels a call; an account with
    // more folders than that has the rest taken off by the single trash().
    const QStringList remove = folders.mid(0, 100);
    for (qsizetype at = 0; at < ids.size(); at += 1000) {
        const QStringList chunk = ids.mid(at, 1000);
        m_api->batchModifyLabels(chunk, {QStringLiteral("TRASH")}, remove,
                                 [this, gen, chunk](const QJsonObject &, const ApiError &err) {
            if (gen != m_generation) {
                return;
            }
            if (err.isError) {
                // Not accepted as a batch: put them back as they were, and
                // do it the ordinary way, one by one.
                qCWarning(lcSync) << "Batch delete refused (HTTP" << err.httpStatus << "); deleting one by one";
                {
                    const MailCache::Batch batch(*m_cache);
                    for (const QString &id : chunk) {
                        m_cache->setLabels(id, m_labelsBeforeTrash.take(id));
                    }
                }
                for (const QString &id : chunk) {
                    trash(id);
                }
                return;
            }
            for (const QString &id : chunk) {
                emit trashSucceeded(id);
            }
            m_labelsRefreshSoon->start(); // the counts
        });
    }
}

bool GmailSyncEngine::untrash(const QString &id)
{
    if (!m_labelsBeforeTrash.contains(id)) {
        return false;
    }
    const QStringList before = m_labelsBeforeTrash.take(id);
    const QJsonObject trashedJson{{QStringLiteral("labelIds"), QJsonArray::fromStringList(m_cache->summary(id).labels)}};
    m_cache->setLabels(id, before); // optimistic: back where it was
    emit messagesChanged();
    if (m_trashInFlight.contains(id)) {
        // The trash call hasn't come back; untrash once it has, so the two
        // can't cross on the wire.
        m_untrashQueued.insert(id);
        return true;
    }
    sendUntrash(id, before, trashedJson);
    return true;
}

void GmailSyncEngine::sendUntrash(const QString &id, const QStringList &before, const QJsonObject &trashedJson)
{
    const QStringList trashed = labelIds(trashedJson);
    m_api->untrashMessage(id, [this, id, before, trashed](const QJsonObject &json, const ApiError &err) {
        if (err.isError) {
            m_cache->setLabels(id, trashed);
            m_labelsBeforeTrash.insert(id, before);
            reportError(err, tr("Undoing the move to Trash"));
            emit messagesChanged();
            return;
        }
        // untrash only removes TRASH; INBOX (and UNREAD, user labels) may
        // need putting back.
        const QStringList now = labelIds(json);
        QStringList missing;
        for (const QString &l : before) {
            if (!now.contains(l) && l != QLatin1String("TRASH")) {
                missing << l;
            }
        }
        if (missing.isEmpty()) {
            if (!now.isEmpty()) {
                m_cache->setLabels(id, now);
                emit messagesChanged();
            }
            return;
        }
        m_api->modifyLabels(id, missing, {}, [this, id](const QJsonObject &json2, const ApiError &err2) {
            if (err2.isError) {
                reportError(err2, tr("Undoing the move to Trash"));
                return;
            }
            const QStringList labels = labelIds(json2);
            if (!labels.isEmpty()) {
                m_cache->setLabels(id, labels);
                emit messagesChanged();
            }
        });
    });
}

void GmailSyncEngine::markUnread(const QString &id)
{
    const CachedMessage m = m_cache->summary(id);
    if (m.id.isEmpty() || m.unread()) {
        return;
    }
    modifyOptimistic(id, {QStringLiteral("UNREAD")}, {}, tr("Marking as unread")); // messages.modify addLabelIds
}


void GmailSyncEngine::createLabel(const QString &name, const QString &backgroundColor,
                             std::function<void(const QString &id)> then)
{
    if (!m_running || name.trimmed().isEmpty()) {
        return;
    }
    const QString trimmed = name.trimmed();
    m_api->createLabel(trimmed, backgroundColor, [this, trimmed, then](const QJsonObject &json, const ApiError &err) {
        if (err.isError) {
            if (then) {
                qCWarning(lcSync) << "Creating folder" << trimmed << "refused with HTTP" << err.httpStatus << err.reason;
                then({});
            } else {
                reportError(err, tr("Creating folder \"%1\"").arg(trimmed));
            }
            return;
        }
        // Refresh so the new label (with counts) appears under Gmail Labels.
        const QString id = json.value(QStringLiteral("id")).toString();
        refreshLabels([then, id] {
            if (then && !id.isEmpty()) {
                then(id);
            }
        });
    });
}

void GmailSyncEngine::renameLabel(const QString &id, const QString &newName)
{
    if (!m_running || id.isEmpty() || newName.trimmed().isEmpty()) {
        return;
    }
    const QString trimmed = newName.trimmed();
    QString color;
    for (const CachedLabel &l : m_cache->labels()) {
        if (l.id == id) {
            color = l.color;
            break;
        }
    }
    m_api->updateLabel(id, trimmed, color, [this, id, trimmed](const QJsonObject &, const ApiError &err) {
        if (err.isError) {
            reportError(err, tr("Renaming folder"));
            return;
        }
        refreshLabels();
    });
}

void GmailSyncEngine::setFlag(const QString &id, const QString &color)
{
    if (!m_running || id.isEmpty()) {
        return;
    }
    const CachedMessage m = m_cache->summary(id);
    if (m.id.isEmpty()) {
        return;
    }
    m_cache->setFlag(id, color);
    const QString starred = QStringLiteral("STARRED");
    const bool isStarred = m.labels.contains(starred);
    if (color.isEmpty() && isStarred) {
        modifyOptimistic(id, {}, {starred}, tr("Clearing the flag"));
    } else if (!color.isEmpty() && !isStarred) {
        modifyOptimistic(id, {starred}, {}, tr("Flagging"));
    } else {
        emit messagesChanged(); // only the colour changed
    }
}

void GmailSyncEngine::listTrash(std::function<void(bool, const QStringList &)> done, const QString &pageToken,
                           std::shared_ptr<QStringList> sofar)
{
    if (!sofar) {
        sofar = std::make_shared<QStringList>();
    }
    const int gen = m_generation;
    m_api->listMessages(QStringLiteral("TRASH"), 500, pageToken,
                        [this, gen, done, sofar](const QJsonObject &json, const ApiError &err) {
        if (gen != m_generation) {
            return;
        }
        if (err.isError) {
            done(false, *sofar);
            return;
        }
        for (const auto &v : json.value(QStringLiteral("messages")).toArray()) {
            sofar->append(v.toObject().value(QStringLiteral("id")).toString());
        }
        const QString next = json.value(QStringLiteral("nextPageToken")).toString();
        if (next.isEmpty()) {
            done(true, *sofar);
        } else {
            listTrash(done, next, sofar);
        }
    }, GmailClient::Priority::Interactive); // Empty Trash: someone is waiting, don't queue behind background paging
}

void GmailSyncEngine::emptyTrash()
{
    if (!m_running) {
        return;
    }
    listTrash([this](bool ok, const QStringList &ids) {
        if (!ok) {
            emit trashEmptied(-1);
            return;
        }
        m_cache->setPurged(ids);
        emit messagesChanged();
        emit labelsChanged(); // the sidebar's Trash count
        emit trashEmptied(int(ids.size()));
    });
}

// ---- Empty Junk ----------------------------------------------------------

struct GmailSyncEngine::JunkRun
{
    int gen = 0;
    int total = 0;
    int done = 0;
    bool cancel = false;
    QStringList ids;  // every id in Spam when the run began
    qsizetype next = 0;
};

void GmailSyncEngine::countJunk(JunkCountCb cb)
{
    const auto cached = [this]() {
        for (const CachedLabel &l : m_cache->labels()) {
            if (l.id == QLatin1String("SPAM")) {
                return l.total;
            }
        }
        return 0;
    };
    if (!m_running) {
        cb(cached(), false, tr("Not signed in."));
        return;
    }
    const int gen = m_generation;
    m_api->getLabel(QStringLiteral("SPAM"), [this, gen, cb, cached](const QJsonObject &json, const ApiError &err) {
        if (gen != m_generation) {
            cb(cached(), false, tr("Signed out."));
            return;
        }
        if (err.isError || !json.contains(QStringLiteral("messagesTotal"))) {
            cb(cached(), false, err.isError ? (err.message.isEmpty() ? tr("HTTP %1").arg(err.httpStatus) : err.message)
                                            : tr("Gmail didn't say."));
            return;
        }
        cb(json.value(QStringLiteral("messagesTotal")).toInt(), true, {});
    });
}

void GmailSyncEngine::emptyJunk()
{
    if (m_junk) {
        return; // one at a time
    }
    auto run = std::make_shared<JunkRun>();
    run->gen = m_generation;
    m_junk = run;
    if (!m_running) {
        finishJunk(run, tr("Not signed in."));
        return;
    }
    junkList(run, {});
}

void GmailSyncEngine::cancelEmptyJunk()
{
    if (m_junk) {
        m_junk->cancel = true; // takes effect when the request in flight lands
    }
}

// Every id in Spam, a page at a time (ids only; Gmail lists Spam when it is
// asked for by label).
void GmailSyncEngine::junkList(std::shared_ptr<JunkRun> run, const QString &pageToken)
{
    m_api->listMessages(QStringLiteral("SPAM"), 500, pageToken,
                        [this, run](const QJsonObject &json, const ApiError &err) {
        if (run->gen != m_generation || m_junk != run) {
            return;
        }
        if (err.isError) {
            reportError(err, tr("Listing Spam"));
            finishJunk(run, tr("Couldn't list Spam: %1").arg(err.message.isEmpty() ? QString::number(err.httpStatus) : err.message));
            return;
        }
        for (const auto &v : json.value(QStringLiteral("messages")).toArray()) {
            run->ids.append(v.toObject().value(QStringLiteral("id")).toString());
        }
        const QString next = json.value(QStringLiteral("nextPageToken")).toString();
        if (!next.isEmpty() && !run->cancel) {
            junkList(run, next);
            return;
        }
        run->total = int(run->ids.size());
        emit junkEmptyProgress(0, run->total);
        if (run->total > 0) {
            emit statusChanged(tr("Emptying Junk: 0 of %1\u2026").arg(run->total));
        }
        junkStep(run);
    }, GmailClient::Priority::Interactive); // someone is waiting: not behind background paging
}

void GmailSyncEngine::junkStep(std::shared_ptr<JunkRun> run)
{
    if (run->gen != m_generation || m_junk != run) {
        return;
    }
    if (run->cancel || run->next >= run->ids.size()) {
        refreshLabels({}, true); // Spam's, Trash's and the Inbox's new counts
        finishJunk(run, {});
        return;
    }
    const QStringList chunk = run->ids.mid(run->next, kEmptyJunkBatch);
    const QStringList remove{QStringLiteral("SPAM"), kInbox};
    m_api->batchModifyLabels(chunk, {QStringLiteral("TRASH")}, remove,
                             [this, run, chunk, remove](const QJsonObject &, const ApiError &err) {
        if (run->gen != m_generation || m_junk != run) {
            return;
        }
        if (err.isError) {
            // GmailClient has already retried with backoff (429 / 5xx, Retry-After).
            reportError(err, tr("Emptying Junk"));
            refreshLabels({}, true);
            finishJunk(run, tr("Gmail refused the move: %1")
                                .arg(err.message.isEmpty() ? QString::number(err.httpStatus) : err.message));
            return;
        }
        {
            const MailCache::Batch batch(*m_cache);
            for (const QString &messageId : chunk) {
                if (m_cache->contains(messageId)) {
                    m_cache->modifyLabels(messageId, {QStringLiteral("TRASH")}, remove);
                }
            }
        }
        run->next += chunk.size();
        run->done += int(chunk.size());
        emit messagesChanged();
        emit junkEmptyProgress(run->done, run->total);
        emit statusChanged(tr("Emptying Junk: %1 of %2\u2026").arg(run->done).arg(run->total));
        QTimer::singleShot(0, this, [this, run] { junkStep(run); });
    });
}

void GmailSyncEngine::finishJunk(const std::shared_ptr<JunkRun> &run, const QString &error)
{
    if (m_junk != run) {
        return; // reported already
    }
    m_junk.reset();
    emit messagesChanged();
    emit labelsChanged();
    emit junkEmptied(run->done, run->total, run->cancel && error.isEmpty() && run->done < run->total, error);
}

void GmailSyncEngine::prunePurged()
{
    if (!m_running || m_cache->purged().isEmpty()) {
        return;
    }
    m_lastPruneMs = monoMs();
    listTrash([this](bool ok, const QStringList &ids) {
        if (!ok) {
            return;
        }
        // Still in Gmail's Trash: still hidden. Anything else has been
        // erased by Gmail, or restored, and needs no entry.
        const QSet<QString> purged = m_cache->purged();
        QStringList keep;
        for (const QString &id : ids) {
            if (purged.contains(id)) {
                keep.append(id);
            }
        }
        if (keep.size() != purged.size()) {
            m_cache->setPurged(keep);
            emit messagesChanged();
            emit labelsChanged();
        }
    });
}

void GmailSyncEngine::emptyLabel(const QString &id, int round, std::shared_ptr<QStringList> moved)
{
    if (!m_running || id.isEmpty()) {
        return;
    }
    if (!moved) {
        moved = std::make_shared<QStringList>();
    }
    const int gen = m_generation;
    const auto done = [this, id, moved]() {
        refreshLabels();
        emit messagesChanged();
        emit labelEmptied(id, *moved);
    };
    if (round >= kEmptyFolderRounds) {
        done(); // 10,000 messages: the rest on the next Empty Folder
        return;
    }
    // Trashed mail isn't listed, so each round asks for the first page again.
    m_api->listMessages(id, 500, {}, [this, gen, id, round, done, moved](const QJsonObject &json, const ApiError &err) {
        if (gen != m_generation) {
            return;
        }
        if (err.isError) {
            reportError(err, tr("Emptying folder"));
            done();
            return;
        }
        QStringList ids;
        for (const auto &v : json.value(QStringLiteral("messages")).toArray()) {
            ids.append(v.toObject().value(QStringLiteral("id")).toString());
        }
        if (ids.isEmpty()) {
            done();
            return;
        }
        const QStringList remove{id, kInbox};
        m_api->batchModifyLabels(ids, {QStringLiteral("TRASH")}, remove,
                                 [this, gen, id, round, ids, remove, done, moved](const QJsonObject &, const ApiError &err2) {
            if (gen != m_generation) {
                return;
            }
            if (err2.isError) {
                reportError(err2, tr("Emptying folder"));
                done();
                return;
            }
            {
                const MailCache::Batch batch(*m_cache);
                for (const QString &messageId : ids) {
                    if (m_cache->contains(messageId)) {
                        m_cache->modifyLabels(messageId, {QStringLiteral("TRASH")}, remove);
                    }
                }
            }
            moved->append(ids);
            emit messagesChanged();
            emptyLabel(id, round + 1, moved);
        });
    });
}

// Which filed mail is Important: asked of Gmail a folder at a time (the
// cache holds only what has been scrolled to), then the Inbox's taken out.
struct ClearImportantRun {
    QStringList queue; // labels still to ask about; INBOX last
    QSet<QString> filed;
    QSet<QString> inInbox;
};

void GmailSyncEngine::clearImportantFromFiled()
{
    if (!m_running) {
        return;
    }
    auto run = std::make_shared<ClearImportantRun>();
    for (const CachedLabel &l : m_cache->labels()) {
        if (l.type == QLatin1String("user")) {
            run->queue.append(l.id);
        }
    }
    if (run->queue.isEmpty()) {
        emit importantCleared(0, true);
        return;
    }
    run->queue.append(kInbox);
    clearImportantStep(run, {});
}

void GmailSyncEngine::clearImportantStep(std::shared_ptr<ClearImportantRun> run, const QString &pageToken)
{
    const int gen = m_generation;
    const QString important = QStringLiteral("IMPORTANT");
    if (run->queue.isEmpty()) {
        const QStringList ids = (run->filed - run->inInbox).values();
        if (ids.isEmpty()) {
            emit importantCleared(0, true);
            return;
        }
        auto pending = std::make_shared<int>(0);
        auto failed = std::make_shared<bool>(false);
        auto cleared = std::make_shared<int>(0);
        for (qsizetype at = 0; at < ids.size(); at += 1000) { // batchModify's limit
            const QStringList chunk = ids.mid(at, 1000);
            ++*pending;
            m_api->batchModifyLabels(chunk, {}, {important},
                                     [this, gen, chunk, important, pending, failed, cleared](const QJsonObject &,
                                                                                             const ApiError &err) {
                if (gen != m_generation) {
                    return;
                }
                if (err.isError) {
                    reportError(err, tr("Clearing Important"));
                    *failed = true;
                } else {
                    const MailCache::Batch batch(*m_cache);
                    for (const QString &messageId : chunk) {
                        if (m_cache->contains(messageId)) {
                            m_cache->modifyLabels(messageId, {}, {important});
                        }
                    }
                    *cleared += int(chunk.size());
                }
                if (--*pending == 0) {
                    refreshLabels();
                    emit messagesChanged();
                    emit importantCleared(*cleared, !*failed);
                }
            });
        }
        return;
    }
    const QString label = run->queue.first();
    m_api->listMessages(QStringList{important, label}, 500, pageToken,
                        [this, gen, run, label](const QJsonObject &json, const ApiError &err) {
        if (gen != m_generation) {
            return;
        }
        if (err.isError) {
            reportError(err, tr("Clearing Important"));
            emit importantCleared(0, false);
            return;
        }
        QSet<QString> &into = label == kInbox ? run->inInbox : run->filed;
        for (const auto &v : json.value(QStringLiteral("messages")).toArray()) {
            into.insert(v.toObject().value(QStringLiteral("id")).toString());
        }
        const QString next = json.value(QStringLiteral("nextPageToken")).toString();
        if (next.isEmpty()) {
            run->queue.removeFirst();
        }
        clearImportantStep(run, next);
    });
}

void GmailSyncEngine::unemptyLabel(const QString &id, const QStringList &messageIds)
{
    if (!m_running || id.isEmpty() || messageIds.isEmpty()) {
        return;
    }
    const int gen = m_generation;
    auto pending = std::make_shared<int>(0);
    for (qsizetype at = 0; at < messageIds.size(); at += 1000) { // batchModify's limit
        const QStringList chunk = messageIds.mid(at, 1000);
        ++*pending;
        m_api->batchModifyLabels(chunk, {id}, {QStringLiteral("TRASH")},
                                 [this, gen, id, chunk, pending](const QJsonObject &, const ApiError &err) {
            if (gen != m_generation) {
                return;
            }
            if (err.isError) {
                reportError(err, tr("Undoing Empty Folder"));
            } else {
                const MailCache::Batch batch(*m_cache);
                for (const QString &messageId : chunk) {
                    if (m_cache->contains(messageId)) {
                        m_cache->modifyLabels(messageId, {id}, {QStringLiteral("TRASH")});
                    }
                }
            }
            if (--*pending == 0) {
                refreshLabels();
                emit messagesChanged();
            }
        });
    }
}

void GmailSyncEngine::restoreFolders(const QString &messageId, const QStringList &before)
{
    if (!m_running || messageId.isEmpty()) {
        return;
    }
    const CachedMessage now = m_cache->summary(messageId);
    if (now.id.isEmpty()) {
        return;
    }
    // Only where it is filed: the folders, the Inbox and Important. Read
    // state, stars and the rest stay as they are now.
    QStringList folders{kInbox, QStringLiteral("IMPORTANT")}; // a move into a folder clears Important
    for (const CachedLabel &l : m_cache->labels()) {
        if (l.type == QLatin1String("user")) {
            folders.append(l.id);
        }
    }
    QStringList add, remove;
    for (const QString &l : std::as_const(folders)) {
        const bool was = before.contains(l);
        const bool is = now.labels.contains(l);
        if (was && !is) {
            add.append(l);
        } else if (!was && is) {
            remove.append(l);
        }
    }
    if (add.isEmpty() && remove.isEmpty()) {
        return;
    }
    modifyOptimistic(messageId, add, remove, tr("Undoing the move"), [this](const ApiError &err) {
        if (!err.isError) {
            m_labelsRefreshSoon->start();
        }
    });
}

void GmailSyncEngine::deleteLabel(const QString &id)
{
    if (!m_running || id.isEmpty()) {
        return;
    }
    // users.labels.delete removes the label from every message; it does not
    // trash or delete the messages themselves.
    m_api->deleteLabel(id, [this, id](const QJsonObject &, const ApiError &err) {
        if (err.isError) {
            reportError(err, tr("Deleting folder"));
            return;
        }
        // Strip the label from the local cache so open views update immediately.
        {
            const MailCache::Batch batch(*m_cache);
            for (const QString &messageId : m_cache->messageIds(id)) {
                m_cache->modifyLabels(messageId, {}, {id});
            }
        }
        refreshLabels();
        emit messagesChanged();
    });
}

void GmailSyncEngine::moveToLabel(const QString &messageId, const QString &targetLabelId)
{
    if (!m_running || messageId.isEmpty() || targetLabelId.isEmpty()) {
        return;
    }
    const CachedMessage before = m_cache->summary(messageId);
    if (before.id.isEmpty()) {
        return;
    }
    // One folder per message: leaving for the target takes it out of the
    // Inbox and out of every other folder (user label) it was in.
    const QString inbox = QStringLiteral("INBOX");
    QStringList add;
    QStringList remove;
    if (!before.labels.contains(targetLabelId)) {
        add.append(targetLabelId);
    }
    if (targetLabelId != inbox && before.labels.contains(inbox)) {
        remove.append(inbox);
    }
    for (const CachedLabel &l : m_cache->labels()) {
        if (l.type == QLatin1String("user") && l.id != targetLabelId && before.labels.contains(l.id)) {
            remove.append(l.id);
        }
    }
    // Gmail marks mail Important by itself; filed mail would otherwise stay
    // listed under Important as well as in its folder.
    const QString important = QStringLiteral("IMPORTANT");
    if (targetLabelId != inbox && before.labels.contains(important)) {
        remove.append(important);
    }
    if (add.isEmpty() && remove.isEmpty()) {
        return; // already there, and nowhere else
    }

    modifyOptimistic(messageId, add, remove, tr("Moving to folder"), [this](const ApiError &err) {
        if (!err.isError) {
            // Counts on the sidebar are stale until the next label refresh;
            // nudge them without a full sync: once, after the last move of a
            // burst has landed.
            m_labelsRefreshSoon->start();
        }
    });
}

} // namespace zmail
