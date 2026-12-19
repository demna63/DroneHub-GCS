#include "ForwarderUtils.h"

#include <QtCore/QDateTime>
#include <QtCore/QTimeZone>

namespace DroneHub::ForwarderUtils {

bool isLocalNetworkPeer(const QHostAddress& addr)
{
    bool ok = false;
    const quint32 ip = addr.toIPv4Address(&ok);
    if (!ok) {
        return false;
    }
    const quint8 a = (ip >> 24) & 0xFF;
    const quint8 b = (ip >> 16) & 0xFF;
    return a == 127                              // 127.0.0.0/8
        || a == 10                               // 10.0.0.0/8
        || (a == 172 && b >= 16 && b <= 31)      // 172.16.0.0/12
        || (a == 192 && b == 168)                // 192.168.0.0/16
        || (a == 169 && b == 254);               // 169.254.0.0/16
}

QString jsonEscape(const QString& s)
{
    QString out;
    out.reserve(s.size());
    for (const QChar ch : s) {
        switch (ch.unicode()) {
        case '"':  out += QStringLiteral("\\\""); break;
        case '\\': out += QStringLiteral("\\\\"); break;
        case '\n': out += QStringLiteral("\\n"); break;
        case '\r': out += QStringLiteral("\\r"); break;
        case '\t': out += QStringLiteral("\\t"); break;
        default:
            if (ch.unicode() < 0x20) {
                out += QStringLiteral("\\u%1").arg(int(ch.unicode()), 4, 16, QChar('0'));
            } else {
                out += ch;
            }
        }
    }
    return out;
}

QString cotTime(qint64 msSinceEpoch)
{
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(msSinceEpoch, QTimeZone::UTC);
    return dt.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"))
            + QStringLiteral(".%1Z").arg(dt.time().msec() / 10, 2, 10, QChar('0'));
}

bool parseMulticastHostPort(const QString& hostPort, QHostAddress& addr, quint16& port)
{
    const QString trimmed = hostPort.trimmed();
    const qsizetype colon = trimmed.lastIndexOf(QLatin1Char(':'));
    if (colon <= 0) {
        return false;
    }
    const QHostAddress parsed(trimmed.left(colon));
    bool portOk = false;
    const uint p = trimmed.mid(colon + 1).toUInt(&portOk);
    if (parsed.isNull() || parsed.protocol() != QAbstractSocket::IPv4Protocol || !parsed.isMulticast()
            || !portOk || p == 0 || p > 65535) {
        return false;
    }
    addr = parsed;
    port = quint16(p);
    return true;
}

QUrl validateHttpsUrl(const QString& url)
{
    const QUrl u(url.trimmed(), QUrl::StrictMode);
    if (!u.isValid() || u.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) != 0 || u.host().isEmpty()) {
        return {};
    }
    return u;
}

} // namespace DroneHub::ForwarderUtils
