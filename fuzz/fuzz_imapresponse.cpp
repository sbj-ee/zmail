// ImapClient: response framing and parsing, the same two steps a server's
// bytes go through in onReadyRead. responseLength splits the stream into
// responses (lines plus the literals they announce) under a size cap, and
// parseValues turns each one into values. Both read only what the server
// sent, so every count and offset in the input is untrusted.
#include "FuzzCommon.h"
#include "core/ImapClient.h"

extern "C" int LLVMFuzzerInitialize(int *, char ***)
{
    zmail::fuzz::initQt();
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    using zmail::ImapClient;
    QByteArray buf(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
    // A small cap, so the over-the-limit path is reached as often as the rest.
    const qint64 cap = 4096;
    for (int guard = 0; guard < 1000 && !buf.isEmpty(); ++guard) {
        const qsizetype n = ImapClient::responseLength(buf, cap);
        if (n < 0 || n == 0) {
            break;
        }
        if (n > buf.size() || n > cap) {
            __builtin_trap(); // a response must lie within the buffer and the cap
        }
        const QByteArray resp = buf.left(n);
        buf.remove(0, n);
        qsizetype pos = resp.startsWith("* ") ? 2 : 0;
        QList<zmail::ImapValue> values;
        (void)ImapClient::parseValues(resp, pos, values);
        if (pos < 0 || pos > resp.size() + 1) {
            __builtin_trap(); // the parser must stay inside the response
        }
    }
    // The whole input as one response too, framing or not.
    qsizetype pos = 0;
    QList<zmail::ImapValue> values;
    (void)ImapClient::parseValues(QByteArray(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size)), pos,
                                  values);
    return 0;
}
