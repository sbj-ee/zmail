#include "MessageParser.h"

#include "AuthResults.h"

#include "CalendarInvite.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QTextDocumentFragment>

#include <algorithm>
#include <tuple>

namespace zmail::MessageParser {

namespace {
QString header(const QJsonArray &headers, const QString &name)
{
    for (const auto &h : headers) {
        const QJsonObject o = h.toObject();
        if (o.value(QStringLiteral("name")).toString().compare(name, Qt::CaseInsensitive) == 0) {
            return o.value(QStringLiteral("value")).toString();
        }
    }
    return {};
}

QString charsetOf(const QJsonArray &headers)
{
    static const QRegularExpression re(QStringLiteral("charset\\s*=\\s*\"?([^\";\\s]+)"),
                                       QRegularExpression::CaseInsensitiveOption);
    const auto m = re.match(header(headers, QStringLiteral("Content-Type")));
    return m.hasMatch() ? m.captured(1) : QStringLiteral("utf-8");
}

QString decodeText(const QByteArray &raw, const QString &charset)
{
    QStringDecoder dec(charset.toLatin1().constData());
    if (!dec.isValid()) {
        dec = QStringDecoder(QStringDecoder::Utf8);
    }
    return dec.decode(raw);
}

void walk(const QJsonObject &part, Body &out, int depth)
{
    if (depth > 32) {
        return;
    }
    const QString mime = part.value(QStringLiteral("mimeType")).toString().toLower();
    const QString filename = part.value(QStringLiteral("filename")).toString();
    const QJsonObject body = part.value(QStringLiteral("body")).toObject();
    const QJsonArray headers = part.value(QStringLiteral("headers")).toArray();
    const bool attachment =
        !filename.isEmpty() || header(headers, QStringLiteral("Content-Disposition")).startsWith(QLatin1String("attachment"), Qt::CaseInsensitive);

    if (mime.startsWith(QLatin1String("multipart/"))) {
        // At most 1000 parts per multipart, as RawMime reads them.
        const QJsonArray parts = part.value(QStringLiteral("parts")).toArray();
        for (qsizetype i = 0; i < parts.size() && i < 1000; ++i) {
            walk(parts.at(i).toObject(), out, depth + 1);
        }
        return;
    }
    const QString data = body.value(QStringLiteral("data")).toString();
    if (CalendarInvite::isCalendarPart(mime, filename) && out.calendar.isEmpty() && out.calendarAttachmentId.isEmpty()) {
        if (!data.isEmpty()) {
            out.calendar = decodeText(decodeBase64Url(data), charsetOf(headers)).left(CalendarInvite::kMaxBytes);
        } else {
            out.calendarAttachmentId = body.value(QStringLiteral("attachmentId")).toString();
            out.calendarAttachmentSize = body.value(QStringLiteral("size")).toInteger();
        }
    }
    if (attachment) {
        out.attachments.append(filename.isEmpty() ? QStringLiteral("(unnamed)") : filename);
        AttachmentRef ref;
        ref.fileName = out.attachments.last();
        ref.mimeType = mime;
        ref.attachmentId = body.value(QStringLiteral("attachmentId")).toString();
        ref.size = body.value(QStringLiteral("size")).toInteger();
        if (ref.attachmentId.isEmpty()) {
            ref.inlineData = decodeBase64Url(body.value(QStringLiteral("data")).toString());
        }
        out.attachmentRefs.append(ref);
        return;
    }
    if (data.isEmpty()) {
        return;
    }
    if (mime == QLatin1String("text/plain") && out.text.isEmpty()) {
        out.text = decodeText(decodeBase64Url(data), charsetOf(headers));
    } else if (mime == QLatin1String("text/html") && out.html.isEmpty()) {
        out.html = decodeText(decodeBase64Url(data), charsetOf(headers));
    }
}
} // namespace

QByteArray decodeBase64Url(const QString &data)
{
    return QByteArray::fromBase64(data.toLatin1(), QByteArray::Base64UrlEncoding);
}

namespace {

QString unquoteName(QString name)
{
    name = name.trimmed();
    if (name.size() >= 2 && name.startsWith(QLatin1Char('"')) && name.endsWith(QLatin1Char('"'))) {
        name = name.mid(1, name.size() - 2);
    } else if (name.startsWith(QLatin1Char('"'))) {
        name = name.mid(1); // an unbalanced quote, as a broken header may have
    }
    QString out;
    for (int i = 0; i < name.size(); ++i) {
        if (name.at(i) == QLatin1Char('\\') && i + 1 < name.size()) {
            out += name.at(++i);
        } else if (name.at(i) != QLatin1Char('"')) {
            out += name.at(i);
        }
    }
    return out.trimmed();
}

// Removes RFC 5322 comments, keeping quoted text as it is.
QString stripComments(const QString &s)
{
    QString out;
    bool quoted = false;
    int depth = 0;
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('\\') && (quoted || depth > 0) && i + 1 < s.size()) {
            if (depth == 0) {
                out += c;
                out += s.at(i + 1);
            }
            ++i;
            continue;
        }
        if (depth > 0) {
            if (c == QLatin1Char('(')) {
                ++depth;
            } else if (c == QLatin1Char(')')) {
                --depth;
            }
            continue;
        }
        if (c == QLatin1Char('"')) {
            quoted = !quoted;
        } else if (!quoted && c == QLatin1Char('(')) {
            depth = 1;
            out += QLatin1Char(' ');
            continue;
        }
        out += c;
    }
    return out;
}

// Where one person's <address> is in `s`: the indexes of its '<' and '>', or
// {-1, -1}. A display name may hold a decoy ("PayPal <service@paypal.com>"
// <x@evil.example>), quoted or, once encoded-words are decoded, not. The real
// address comes last, so a '>' at the very end settles it, whatever the
// quotes and parentheses before it do; otherwise it is the last pair outside
// quotes.
QPair<int, int> angleAddress(const QString &s)
{
    int end = int(s.size()) - 1;
    while (end >= 0 && s.at(end).isSpace()) {
        --end;
    }
    if (end >= 0 && s.at(end) == QLatin1Char('>')) {
        const int lt = int(s.lastIndexOf(QLatin1Char('<'), end));
        if (lt >= 0 && !QStringView(s).mid(lt + 1, end - lt - 1).trimmed().isEmpty()) {
            return {lt, end};
        }
    }
    QPair<int, int> found{-1, -1};
    bool quoted = false;
    int lt = -1;
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('\\') && quoted) {
            ++i;
        } else if (c == QLatin1Char('"')) {
            quoted = !quoted;
        } else if (!quoted && c == QLatin1Char('<')) {
            lt = i;
        } else if (!quoted && c == QLatin1Char('>') && lt >= 0) {
            if (!QStringView(s).mid(lt + 1, i - lt - 1).trimmed().isEmpty()) {
                found = {lt, i};
            }
            lt = -1;
        }
    }
    return found;
}

} // namespace

// A From header may list several mailboxes. Only the first one is read
// here, so a later "..., PayPal <service@paypal.com>" can't become the
// sender. Commas inside quotes, comments and angle brackets don't count.
static QString firstMailbox(const QString &s)
{
    bool quoted = false;
    int comment = 0;
    int angle = 0;
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('\\') && (quoted || comment > 0)) {
            ++i;
        } else if (comment > 0) {
            comment += c == QLatin1Char('(') ? 1 : c == QLatin1Char(')') ? -1 : 0;
        } else if (c == QLatin1Char('"')) {
            quoted = !quoted;
        } else if (!quoted && c == QLatin1Char('(')) {
            comment = 1;
        } else if (!quoted && c == QLatin1Char('<')) {
            ++angle;
        } else if (!quoted && c == QLatin1Char('>')) {
            angle = std::max(0, angle - 1);
        } else if (!quoted && angle == 0 && c == QLatin1Char(',') &&
                   (QStringView(s).left(i).contains(QLatin1Char('@')) || QStringView(s).left(i).contains(QLatin1Char('>')))) {
            // A comma before any address is part of the name ("Doe, Jane <jane@example.com>").
            return s.left(i);
        }
    }
    return s;
}

QPair<QString, QString> splitAddress(const QString &h)
{
    QString text = firstMailbox(h).trimmed();
    auto [lt, gt] = angleAddress(text);
    if (lt < 0 || gt != text.size() - 1) {
        // A comment after the address may hold a decoy too.
        if (const QString plain = stripComments(text).trimmed(); !plain.isEmpty()) {
            text = plain;
            std::tie(lt, gt) = angleAddress(text);
        }
    }
    if (lt >= 0) {
        const QString addr = text.mid(lt + 1, gt - lt - 1).trimmed();
        const QString name = unquoteName(text.left(lt));
        return {name.isEmpty() ? addr : name, addr};
    }
    // No <address>: a bare address after a quoted name
    // ("PayPal <service@paypal.com>" mallory@example.com) is the address.
    const int sp = int(text.lastIndexOf(QLatin1Char(' ')));
    if (sp > 0 && text.startsWith(QLatin1Char('"'))) {
        const QString last = text.mid(sp + 1);
        if (last.contains(QLatin1Char('@')) && !last.contains(QLatin1Char('"'))) {
            const QString name = unquoteName(text.left(sp));
            return {name.isEmpty() ? last : name, last};
        }
    }
    return {text, text};
}

QString formatAddress(const QString &name, const QString &address)
{
    if (name.isEmpty() || name == address) {
        return address;
    }
    static const QRegularExpression special(QStringLiteral("[()<>\\[\\]:;@\\\\,\"]"));
    QString n = name;
    if (n.contains(special)) {
        n.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        n.replace(QLatin1Char('"'), QStringLiteral("\\\""));
        n = QLatin1Char('"') + n + QLatin1Char('"');
    }
    return QStringLiteral("%1 <%2>").arg(n, address);
}

CachedMessage fromMetadata(const QJsonObject &msg)
{
    CachedMessage m;
    m.id = msg.value(QStringLiteral("id")).toString();
    m.threadId = msg.value(QStringLiteral("threadId")).toString();
    m.historyId = msg.value(QStringLiteral("historyId")).toString().toLongLong();
    m.internalDateMs = msg.value(QStringLiteral("internalDate")).toString().toLongLong();
    m.snippet = QTextDocumentFragment::fromHtml(msg.value(QStringLiteral("snippet")).toString()).toPlainText();
    m.size = msg.value(QStringLiteral("sizeEstimate")).toInteger();
    for (const auto &l : msg.value(QStringLiteral("labelIds")).toArray()) {
        m.labels.append(l.toString());
    }
    const QJsonObject payload = msg.value(QStringLiteral("payload")).toObject();
    const QJsonArray headers = payload.value(QStringLiteral("headers")).toArray();
    const auto from = splitAddress(header(headers, QStringLiteral("From")));
    m.fromName = from.first;
    m.fromAddr = from.second;
    m.to = header(headers, QStringLiteral("To"));
    m.cc = header(headers, QStringLiteral("Cc"));
    m.replyTo = header(headers, QStringLiteral("Reply-To"));
    m.messageIdHeader = header(headers, QStringLiteral("Message-ID")).trimmed();
    m.references = header(headers, QStringLiteral("References")).simplified();
    m.subject = header(headers, QStringLiteral("Subject"));
    if (m.internalDateMs == 0) {
        m.internalDateMs = QDateTime::fromString(header(headers, QStringLiteral("Date")), Qt::RFC2822Date).toMSecsSinceEpoch();
    }
    const QString ctype = header(headers, QStringLiteral("Content-Type")).toLower();
    m.hasAttachment = ctype.startsWith(QLatin1String("multipart/mixed"));
    return m;
}

Body bodyFromFull(const QJsonObject &msg)
{
    Body b;
    const QJsonObject payload = msg.value(QStringLiteral("payload")).toObject();
    walk(payload, b, 0);
    const QJsonArray headers = payload.value(QStringLiteral("headers")).toArray();
    b.listUnsubscribe = header(headers, QStringLiteral("List-Unsubscribe")).simplified();
    b.listUnsubscribePost = header(headers, QStringLiteral("List-Unsubscribe-Post")).simplified();
    b.authResults = Auth::topmostHeader(headers);
    return b;
}

namespace {

struct Piece
{
    int start = 0;
    int end = 0;
};

// Index of the ':' that starts a group ("Friends: ..."), or -1.
int groupColon(const QString &s)
{
    bool quoted = false;
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('\\') && quoted) {
            ++i;
        } else if (c == QLatin1Char('"')) {
            quoted = !quoted;
        } else if (!quoted && (c == QLatin1Char('<') || c == QLatin1Char('@'))) {
            return -1;
        } else if (!quoted && c == QLatin1Char(':')) {
            return i;
        }
    }
    return -1;
}

bool hasAddress(const QString &s)
{
    return s.contains(QLatin1Char('@'));
}

} // namespace

QList<HeaderAddress> parseAddressList(const QString &header)
{
    // 1. Cut at commas and semicolons outside quotes and angle brackets.
    QList<Piece> pieces;
    bool quoted = false;
    int angle = 0;
    int start = 0;
    const auto cut = [&](int at) {
        int a = start;
        int b = at;
        while (a < b && header.at(a).isSpace()) {
            ++a;
        }
        while (b > a && (header.at(b - 1).isSpace() || header.at(b - 1) == QLatin1Char(';'))) {
            --b;
        }
        if (b > a) {
            pieces.append({a, b});
        }
    };
    for (int i = 0; i < header.size(); ++i) {
        const QChar c = header.at(i);
        if (c == QLatin1Char('\\') && quoted && i + 1 < header.size()) {
            ++i;
            continue;
        }
        if (c == QLatin1Char('"')) {
            quoted = !quoted;
        } else if (!quoted && c == QLatin1Char('<')) {
            ++angle;
        } else if (!quoted && c == QLatin1Char('>')) {
            angle = std::max(0, angle - 1);
        } else if (!quoted && angle == 0 && (c == QLatin1Char(',') || c == QLatin1Char(';'))) {
            cut(i);
            start = i + 1;
        }
    }
    cut(header.size());

    // 2. Join a name split at an unquoted comma: a piece without an address
    //    followed by one that has its address in angle brackets.
    QList<Piece> joined;
    for (int i = 0; i < pieces.size(); ++i) {
        Piece p = pieces.at(i);
        while (!hasAddress(header.mid(p.start, p.end - p.start)) && i + 1 < pieces.size() &&
               header.mid(pieces.at(i + 1).start, pieces.at(i + 1).end - pieces.at(i + 1).start).contains(QLatin1Char('<'))) {
            p.end = pieces.at(++i).end;
        }
        joined.append(p);
    }

    // 3. Read each person's name and address.
    QList<HeaderAddress> out;
    for (const Piece &p : joined) {
        QString text = stripComments(header.mid(p.start, p.end - p.start)).trimmed();
        if (const int colon = groupColon(text); colon >= 0) {
            text = text.mid(colon + 1).trimmed(); // drop the group's name
        }
        while (text.endsWith(QLatin1Char(';'))) {
            text.chop(1);
            text = text.trimmed();
        }
        if (!hasAddress(text)) {
            continue;
        }
        HeaderAddress a;
        a.start = p.start;
        a.end = p.end;
        const auto [lt, gt] = angleAddress(text);
        if (lt >= 0) {
            a.email = text.mid(lt + 1, gt - lt - 1).trimmed();
            a.name = unquoteName(text.left(lt));
            if (a.name == a.email) {
                a.name.clear();
            }
        } else {
            a.email = text;
            a.email.remove(QLatin1Char('<'));
            a.email.remove(QLatin1Char('>'));
            a.email = a.email.trimmed();
        }
        if (!hasAddress(a.email) || a.email.contains(QLatin1Char(' '))) {
            // "Jane Doe jane@example.com" isn't a shape we can split; keep the
            // address only if it is the last word.
            const QString last = a.email.section(QLatin1Char(' '), -1);
            if (lt < 0 && hasAddress(last)) {
                a.name = unquoteName(a.email.left(a.email.size() - last.size()));
                a.email = last;
            } else if (!hasAddress(a.email)) {
                continue;
            }
        }
        out.append(a);
    }
    return out;
}

} // namespace zmail::MessageParser
