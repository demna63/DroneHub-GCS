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

/// Default MAVLink forwarding port (QGC's own default is "localhost:14445").
inline constexpr quint16 kDefaultMavlinkForwardPort = 14445;

/// Normalizes the "MAVLink forwarding host" setting into the "host:port" form that
/// QGC's UDPConfiguration::addHost() expects. QGC treats a value without ':' as a host
/// name and sends to port 0, so a bare "14445" became the address 0.0.56.93:0 and every
/// send failed. Rules (value trimmed first):
///   ""              -> ""                      (forwarding unset; left as is)
///   "14445"         -> "localhost:14445"       (a bare port 1..65535)
///   "host"          -> "host:14445"            (no port: QGC default port)
///   "host:port"     -> unchanged when port is 1..65535
/// Anything else (port 0 / >65535 / non-numeric, more than one ':') is returned trimmed
/// but otherwise unchanged and \a valid is set to false.
QString normalizeMavlinkForwardHost(const QString& value, bool* valid = nullptr);

} // namespace DroneHub::ForwarderUtils
