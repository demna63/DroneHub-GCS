/****************************************************************************
 * DroneHub GCS — pure helpers shared by CotForwarder / DroneHubCloudForwarder.
 *
 * QtCore/QtNetwork only (no QGC types), so custom/test/ can unit-test them
 * without building the whole application.
 ****************************************************************************/
#pragma once

#include <QtCore/QString>
#include <QtCore/QUrl>
#include <QtCore/QtGlobal>
#include <QtNetwork/QHostAddress>

namespace DroneHub::ForwarderUtils {

/// true only for loopback / RFC1918 private / link-local (169.254/16) IPv4,
/// including IPv4-mapped IPv6 (::ffff:a.b.c.d). Everything else (public IPv4, native IPv6) is false.
bool isLocalNetworkPeer(const QHostAddress& addr);

/// Escapes a string for embedding in a JSON string literal (quotes, backslash, control chars).
QString jsonEscape(const QString& s);

/// CoT timestamp: UTC "yyyy-MM-ddTHH:mm:ss.ccZ" (two fractional digits).
QString cotTime(qint64 msSinceEpoch);

/// Parses "a.b.c.d:port" into a multicast address and port 1..65535.
/// Returns false (outputs untouched) for anything else.
bool parseMulticastHostPort(const QString& hostPort, QHostAddress& addr, quint16& port);

/// Validates a cloud endpoint: must be a well-formed https:// URL with a host.
/// Returns the normalized URL, or an invalid QUrl when rejected.
QUrl validateHttpsUrl(const QString& url);

} // namespace DroneHub::ForwarderUtils
