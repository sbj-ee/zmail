#pragma once

#include <QTime>

namespace zmail {

// Settings > Sounds > Quiet hours: between `from` and `to` each day the
// new-mail sound doesn't play (the desktop notification, if on, still shows).
// The window may cross midnight (22:00 to 07:00). from == to is an empty
// window, so it never mutes.
struct QuietHours
{
    static constexpr const char *kEnabledKey = "notify/quietHours/enabled";
    static constexpr const char *kFromKey = "notify/quietHours/from";
    static constexpr const char *kToKey = "notify/quietHours/to";

    bool enabled = false;
    QTime from = QTime(22, 0);
    QTime to = QTime(7, 0);

    // True when `t` falls in the window [from, to). Pure, for tests.
    bool contains(const QTime &t) const;
    bool activeNow() const { return contains(QTime::currentTime()); }

    static QuietHours load(); // QSettings; defaults when unset or unreadable
    void save() const;
    bool operator==(const QuietHours &) const = default;
};

} // namespace zmail
