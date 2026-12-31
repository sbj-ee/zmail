#pragma once

#include "MailCache.h"

#include <QJsonObject>

namespace zmail {

// Turn Gmail API message resources into CachedMessage.
namespace MessageParser {

// format=metadata or format=full: headers, labels, snippet, size, date.
CachedMessage fromMetadata(const QJsonObject &msg);

struct AttachmentRef
{
    QString fileName;
    QString mimeType;
    QString attachmentId; // users.messages.attachments.get; "" = inline data
    QByteArray inlineData; // small parts Gmail returns inline
    qint64 size = 0;
};

struct Body
{
    QString text;
    QString html;
    QStringList attachments; // file names
    QList<AttachmentRef> attachmentRefs;
    // List-Unsubscribe / List-Unsubscribe-Post, as sent ("" = none).
    QString listUnsubscribe;
    QString listUnsubscribePost;
    // The topmost Authentication-Results header, as sent ("" = none).
    QString authResults;
    // The first calendar part (text/calendar, *.ics): its text when Gmail
    // sent it inline, otherwise the attachment to fetch it from.
    QString calendar;
    QString calendarAttachmentId;
    qint64 calendarAttachmentSize = 0;
};
// format=full: walk the MIME tree (multipart/alternative, mixed, related),
// base64url-decode bodies and convert from the part's charset.
Body bodyFromFull(const QJsonObject &msg);

// "Ada Lovelace <ada@example.org>" -> {"Ada Lovelace", "ada@example.org"}
// The address is the one mail systems use: an address written inside the
// display name ("PayPal <service@paypal.com>" <x@evil.example>) stays in the
// name. The name comes back without its quotes and backslash escapes.
QPair<QString, QString> splitAddress(const QString &header);
// The reverse: name <address>, with the name quoted if it holds a character
// (a comma, <, @, a quote ...) that would otherwise read as address syntax.
QString formatAddress(const QString &name, const QString &address);

// One person in an address header (From, To, Cc, Bcc), with where they are
// written in the header text, so a click on the shown header can find them.
struct HeaderAddress
{
    QString name;  // display name, outer quotes stripped and quoted-pairs unescaped; "" if none
    QString email; // the address, as written
    int start = 0; // first character of this person in the header text
    int end = 0;   // one past the last character (the separating comma isn't included)
};
// Splits an address list into its people. Commas and semicolons inside
// quoted names or <angle brackets> don't separate; a quoted display name
// whose comma was written without quotes (From is shown as `Last, First
// <a@example.com>`) is joined back together; group names ("Friends:") and
// entries without an address are left out.
QList<HeaderAddress> parseAddressList(const QString &header);
QByteArray decodeBase64Url(const QString &data);

} // namespace MessageParser
} // namespace zmail
