#include "QuietHours.h"

#include <QSettings>
#include <QString>

namespace zmail {

bool QuietHours::contains(const QTime &t) const
{
    if (!enabled || !from.isValid() || !to.isValid() || !t.isValid() || from == to) {
        return false;
    }
    if (from < to) {
        return t >= from && t < to;
    }
    return t >= from || t < to; // crosses midnight
}

QuietHours QuietHours::load()
{
    const QSettings s;
    QuietHours q;
    q.enabled = s.value(QLatin1String(kEnabledKey), false).toBool();
    const QTime from = QTime::fromString(s.value(QLatin1String(kFromKey)).toString(), QStringLiteral("HH:mm"));
    const QTime to = QTime::fromString(s.value(QLatin1String(kToKey)).toString(), QStringLiteral("HH:mm"));
    if (from.isValid()) {
        q.from = from;
    }
    if (to.isValid()) {
        q.to = to;
    }
    return q;
}

void QuietHours::save() const
{
    QSettings s;
    s.setValue(QLatin1String(kEnabledKey), enabled);
    s.setValue(QLatin1String(kFromKey), from.toString(QStringLiteral("HH:mm")));
    s.setValue(QLatin1String(kToKey), to.toString(QStringLiteral("HH:mm")));
}

} // namespace zmail
