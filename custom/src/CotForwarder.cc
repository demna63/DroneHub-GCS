#include "CotForwarder.h"

#include "Vehicle.h"
#include <climits>
#include "MultiVehicleManager.h"
#include "QmlObjectListModel.h"
#include "FactGroup.h"
#include "Fact.h"
#include "VehicleLinkManager.h"
#include "VehicleGPSFactGroup.h"

#include <QDateTime>
#include <QtCore/QTimeZone>
#include <QDebug>
#include <QNetworkInterface>
#include <QGeoCoordinate>
#include <QtMath>

#include <algorithm>
#include <utility>

namespace {
constexpr const char* kBridgeVersion = "0.3.0";
/// ჩეჭდილ კლიენტის ზღვარ: ~1 Hz × ~400 B × N დრონი → 256 KiB = წუთებ ჩეჭდება.
constexpr qint64 kMaxClientBacklogBytes = 256 * 1024;
/// TCP plugin კლიენტების ზედა ზღვარი (resource exhaustion LAN-იდან).
constexpr int kMaxTcpClients = 8;
/// plugin-ი payload-ს არ აგზავნის; inbound buffer-ს ვზღუდავთ და ვაგდებთ.
constexpr qint64 kClientReadLimit = 4096;
constexpr double kMinRateHz = 0.1;
constexpr double kMaxRateHz = 10.0;

/// true მხოლოდ loopback / RFC1918 private / link-local (169.254/16) IPv4-ზე.
/// IPv4-mapped IPv6 (::ffff:a.b.c.d) ასევე სწორად იკითხება (toIPv4Address).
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
}

CotForwarder::CotForwarder(QObject* parent)
    : QObject(parent)
{
    _timer.setInterval(1000);
    connect(&_timer, &QTimer::timeout, this, &CotForwarder::_tick);
    connect(&_tcpServer, &QTcpServer::newConnection, this, &CotForwarder::_onNewTcpConnection);
}

CotForwarder::~CotForwarder()
{
    setEnabled(false);
}

void CotForwarder::setEnabled(bool enabled)
{
    if (_enabled == enabled) {
        return;
    }
    _enabled = enabled;
    if (enabled) {
        // setMulticastInterface() bound socket-ს ითხოვს (თორემ ჩუმად იგნორირდება)
        if (_udp.state() != QAbstractSocket::BoundState
                && !_udp.bind(QHostAddress::AnyIPv4, 0, QAbstractSocket::ShareAddress)) {
            const QString err = QStringLiteral("DHGM: UDP bind ვერ მოხერხდა — %1 (CoT გამორთულია, TCP რჩება)")
                                    .arg(_udp.errorString());
            qWarning() << err;
            emit statusChanged(err);
        }
        _udp.setSocketOption(QAbstractSocket::MulticastTtlOption, 1);
        (void)_listenTcp();
        _timer.start(int(1000.0 / qBound(kMinRateHz, _rateHz, kMaxRateHz)));
        _prevActiveSysids.clear();
        emit statusChanged(QStringLiteral("DHGM forwarding ჩართული"));
    } else {
        _timer.stop();
        const QList<QTcpSocket*> clients = _tcpClients;
        _tcpClients.clear();  // _onTcpDisconnected-ის removeAll no-op-ია
        for (QTcpSocket* c : clients) {
            c->disconnect(this);
            c->abort();
            c->deleteLater();
        }
        if (_tcpServer.isListening()) {
            _tcpServer.close();
        }
        _prevActiveSysids.clear();
        emit statusChanged(QStringLiteral("DHGM forwarding გამორთული"));
    }
}

void CotForwarder::setCotMulticast(const QString& hostPort)
{
    const QString trimmed = hostPort.trimmed();
    const int colon = trimmed.lastIndexOf(':');
    if (colon <= 0) {
        qWarning() << "DHGM: invalid CoT multicast (expected host:port), keeping" << _cotAddr.toString() << _cotPort << "—" << trimmed;
        return;
    }
    const QHostAddress addr(trimmed.left(colon));
    bool portOk = false;
    const uint port = trimmed.mid(colon + 1).toUInt(&portOk);
    if (addr.isNull() || !addr.isMulticast() || !portOk || port == 0 || port > 65535) {
        qWarning() << "DHGM: invalid CoT multicast, keeping" << _cotAddr.toString() << _cotPort << "—" << trimmed;
        return;
    }
    _cotAddr = addr;
    _cotPort = quint16(port);
}

void CotForwarder::setPluginTcpPort(quint16 port)
{
    if (port == _tcpPort && (_tcpServer.isListening() || !_enabled)) {
        return;
    }
    _tcpPort = port;
    if (_tcpServer.isListening()) {
        _tcpServer.close();  // port შეიცვალა → ახალ port-ზე re-listen
    }
    if (_enabled) {
        (void)_listenTcp();
    }
}

bool CotForwarder::_listenTcp()
{
    if (_tcpPort == 0 || _tcpServer.isListening()) {
        return _tcpServer.isListening();
    }
    // 0.0.0.0 — ტელეფონი/plugin ქსელიდანაც წვდება (Python bridge-ის იგივე)
    if (!_tcpServer.listen(QHostAddress::AnyIPv4, _tcpPort)) {
        const QString err = QStringLiteral("DHGM: TCP :%1 listen ვერ მოხერხდა — %2")
                                .arg(_tcpPort).arg(_tcpServer.errorString());
        qWarning() << err;
        emit statusChanged(err);
        return false;
    }
    return true;
}

QString CotForwarder::_jsonEscape(const QString& s)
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

void CotForwarder::setRateHz(double hz)
{
    _rateHz = qIsFinite(hz) ? qBound(kMinRateHz, hz, kMaxRateHz) : 1.0;
    if (_timer.isActive()) {
        _timer.setInterval(int(1000.0 / _rateHz));
    }
}

void CotForwarder::setStaleSeconds(double s) { _staleS = qIsFinite(s) ? qBound(1.0, s, 3600.0) : 10.0; }

QString CotForwarder::_cotTime(qint64 ms)
{
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC);
    return dt.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"))
            + QStringLiteral(".%1Z").arg(dt.time().msec() / 10, 2, 10, QChar('0'));
}

static double vfg(Vehicle* v, const QString& name, double dflt)
{
    FactGroup* fg = v ? v->vehicleFactGroup() : nullptr;
    Fact* f = fg ? fg->getFact(name) : nullptr;
    return (f && f->rawValue().isValid()) ? f->rawValue().toDouble() : dflt;
}

static Fact* gpsFact(Vehicle* v, const char* name)
{
    if (!v) {
        return nullptr;
    }
    FactGroup* gps = v->gpsFactGroup();
    return gps ? gps->getFact(QString::fromUtf8(name)) : nullptr;
}

static double batteryPct(Vehicle* v)
{
    QmlObjectListModel* batts = v->batteries();
    if (!batts || batts->count() == 0) {
        return -1.0;
    }
    FactGroup* bg = qobject_cast<FactGroup*>(batts->get(0));
    if (!bg) {
        return -1.0;
    }
    Fact* pct = bg->getFact(QStringLiteral("percentRemaining"));
    return (pct && pct->rawValue().isValid()) ? pct->rawValue().toDouble() : -1.0;
}

QString CotForwarder::_gpsFixName(int fixType)
{
    switch (fixType) {
    case 0:
    case 1: return QStringLiteral("NO");
    case 2: return QStringLiteral("2D");
    case 3: return QStringLiteral("3D");
    case 4: return QStringLiteral("DGPS");
    case 5:
    case 6: return QStringLiteral("RTK");
    default: return QStringLiteral("UNKNOWN");
    }
}

double CotForwarder::_courseDeg(Vehicle* v)
{
    const double hdg = vfg(v, QStringLiteral("heading"), qQNaN());
    if (qIsFinite(hdg)) {
        return hdg;
    }
    Fact* cog = gpsFact(v, "courseOverGround");
    if (cog && cog->rawValue().isValid()) {
        return cog->rawValue().toDouble();
    }
    return 0.0;
}

int CotForwarder::_rssiDbm(Vehicle* v)
{
    // QGC 5.1: LRSSI lives in the "radioStatus" FactGroup (Vehicle::telemetryLRSSI() was removed).
    FactGroup* radio = v ? v->radioStatusFactGroup() : nullptr;
    Fact* lrssi = radio ? radio->getFact(QStringLiteral("lrssi")) : nullptr;
    const int rssi = (lrssi && lrssi->rawValue().isValid()) ? lrssi->rawValue().toInt() : 0;
    // QGC: 0 = unknown; plugin-ში dBm ვაჩვენებთ მხოლოდ როცა მოდის
    if (rssi == 0) {
        return INT_MIN;
    }
    return rssi;
}

int CotForwarder::_rcRssiPct(Vehicle* v)
{
    // QGC: 0..100 % (low-pass filtered), 255 = invalid/unknown
    // QGC 5.1: rcRSSI is a Fact in the "vehicle" FactGroup (was Vehicle::rcRSSI()).
    const int rc = static_cast<int>(vfg(v, QStringLiteral("rcRSSI"), 255.0));
    return (rc >= 0 && rc <= 100) ? rc : -1;
}

bool CotForwarder::_vehicleActive(Vehicle* v, qint64 /*nowMs*/) const
{
    if (!v || !v->coordinate().isValid()) {
        return false;
    }
    // fix-ის გარეშე autopilot-ებ lat=lon=0 აგზავნიან → Null Island-ზე მარკერი
    if (qFuzzyIsNull(v->coordinate().latitude()) && qFuzzyIsNull(v->coordinate().longitude())) {
        return false;
    }
    VehicleLinkManager* lm = v->vehicleLinkManager();
    if (lm && lm->communicationLost()) {
        return false;
    }
    return true;
}

QByteArray CotForwarder::_buildCot(Vehicle* v, qint64 nowMs) const
{
    const QGeoCoordinate c = v->coordinate();
    const QString uid = QStringLiteral("DHGM.%1").arg(v->id());
    const QString callsign = QStringLiteral("%1-%2").arg(_prefix).arg(v->id());
    const double hae = vfg(v, QStringLiteral("altitudeAMSL"), 0.0);
    const double agl = vfg(v, QStringLiteral("altitudeRelative"), 0.0);
    const double spd = vfg(v, QStringLiteral("groundSpeed"), 0.0);
    const double hdg = _courseDeg(v);
    const double bat = batteryPct(v);

    QString remarks = QStringLiteral("ALT %1 m AGL | SPD %2 m/s")
            .arg(agl, 0, 'f', 0).arg(spd, 0, 'f', 1);
    if (bat >= 0) {
        remarks += QStringLiteral(" | BAT %1%").arg(int(bat));
    }

    const QString xml = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<event version=\"2.0\" uid=\"%1\" type=\"a-f-A-M-F-Q\" how=\"m-g\" time=\"%2\" start=\"%2\" stale=\"%3\">"
        "<point lat=\"%4\" lon=\"%5\" hae=\"%6\" ce=\"10.0\" le=\"10.0\"/>"
        "<detail><contact callsign=\"%7\"/><track speed=\"%8\" course=\"%9\"/>"
        "<precisionlocation geopointsrc=\"GPS\" altsrc=\"GPS\"/><remarks>%10</remarks></detail>"
        "</event>")
        .arg(uid, _cotTime(nowMs), _cotTime(nowMs + qint64(_staleS * 1000)))
        .arg(c.latitude(), 0, 'f', 7).arg(c.longitude(), 0, 'f', 7).arg(hae, 0, 'f', 1)
        .arg(callsign.toHtmlEscaped()).arg(spd, 0, 'f', 2).arg(hdg, 0, 'f', 1).arg(remarks.toHtmlEscaped());
    return xml.toUtf8();
}

QByteArray CotForwarder::_buildJson(Vehicle* v, qint64 nowMs) const
{
    const QGeoCoordinate c = v->coordinate();
    const double bat = batteryPct(v);
    const double course = _courseDeg(v);

    Fact* lock = gpsFact(v, "lock");
    const int fixType = (lock && lock->rawValue().isValid()) ? lock->rawValue().toInt() : 0;
    Fact* sats = gpsFact(v, "count");
    const int satCount = (sats && sats->rawValue().isValid()) ? sats->rawValue().toInt() : -1;
    const int rssi = _rssiDbm(v);
    const int rcPct = _rcRssiPct(v);

    QString j = QStringLiteral(
        "{\"type\":\"telemetry\",\"ts\":%1,\"sysid\":%2,\"callsign\":\"%3-%2\","
        "\"lat\":%4,\"lon\":%5,\"speed_mps\":%6,\"course_deg\":%7,"
        "\"alt_agl_m\":%8,\"alt_msl_m\":%9,\"flight_mode\":\"%10\",\"gps_fix\":\"%11\"")
        .arg(nowMs / 1000.0, 0, 'f', 3).arg(v->id()).arg(_prefix)
        .arg(c.latitude(), 0, 'f', 7).arg(c.longitude(), 0, 'f', 7)
        .arg(vfg(v, QStringLiteral("groundSpeed"), 0.0), 0, 'f', 2)
        .arg(course, 0, 'f', 1)
        .arg(vfg(v, QStringLiteral("altitudeRelative"), 0.0), 0, 'f', 1)
        .arg(vfg(v, QStringLiteral("altitudeAMSL"), 0.0), 0, 'f', 1)
        .arg(_jsonEscape(v->flightMode())).arg(_gpsFixName(fixType));
    if (bat >= 0) {
        j += QStringLiteral(",\"battery_pct\":%1").arg(int(bat));
    }
    if (satCount >= 0) {
        j += QStringLiteral(",\"satellites\":%1").arg(satCount);
    }
    if (rssi != INT_MIN) {
        j += QStringLiteral(",\"rssi_dbm\":%1").arg(rssi);
    }
    if (rcPct >= 0) {
        j += QStringLiteral(",\"rc_rssi_pct\":%1").arg(rcPct);
    }
    j += QStringLiteral("}\n");
    return j.toUtf8();
}

QList<QNetworkInterface> CotForwarder::_multicastInterfaces()
{
    QList<QNetworkInterface> result;
    const QList<QNetworkInterface> ifaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& iface : ifaces) {
        const QNetworkInterface::InterfaceFlags f = iface.flags();
        if (!f.testFlag(QNetworkInterface::IsUp)
                || !f.testFlag(QNetworkInterface::IsRunning)
                || !f.testFlag(QNetworkInterface::CanMulticast)
                || f.testFlag(QNetworkInterface::IsLoopBack)) {
            continue;
        }
        const QList<QNetworkAddressEntry> entries = iface.addressEntries();
        const bool hasIPv4 = std::any_of(entries.cbegin(), entries.cend(), [](const QNetworkAddressEntry& e) {
            return e.ip().protocol() == QAbstractSocket::IPv4Protocol;
        });
        if (hasIPv4) {
            result.append(iface);
        }
    }
    return result;
}

/// multicast ყოველ up/multicast-capable IPv4 ინტერფეისზე: default route შეიძლება
/// VPN-ზე ან virtual NIC-ზე გადიოდეს და Wi-Fi-ზე მყოფ ტაბლეტამდე არ აღწევდეს.
/// ინტერფეისები tick-ზე ერთხელ ითვლება, setMulticastInterface — ინტერფეისზე ერთხელ.
void CotForwarder::_sendCotMulticast(const QList<QByteArray>& xmls)
{
    if (xmls.isEmpty() || _udp.state() != QAbstractSocket::BoundState) {
        return;
    }
    int sent = 0;
    const QList<QNetworkInterface> ifaces = _multicastInterfaces();
    for (const QNetworkInterface& iface : ifaces) {
        _udp.setMulticastInterface(iface);
        for (const QByteArray& xml : xmls) {
            if (_udp.writeDatagram(xml, _cotAddr, _cotPort) > 0) {
                ++sent;
            }
        }
    }
    if (sent == 0) {
        // fallback: OS-ის default route
        _udp.setMulticastInterface(QNetworkInterface());
        for (const QByteArray& xml : xmls) {
            (void)_udp.writeDatagram(xml, _cotAddr, _cotPort);
        }
    }
}

/// unicast პანელის კლიენტებზე (:4242) — multicast-ის მფილტრავ ქსელებზე ეს მუშაობს.
void CotForwarder::_sendCotUnicast(const QList<QByteArray>& xmls)
{
    if (xmls.isEmpty() || _udp.state() != QAbstractSocket::BoundState) {
        return;
    }
    QSet<quint32> sent;  // ერთ მოწყობილობაზე ერთი პაკეტი, თუნდაც რამდენიმე კავშირი ჰქონდეს
    for (QTcpSocket* c : std::as_const(_tcpClients)) {
        if (!c || c->state() != QAbstractSocket::ConnectedState) {
            continue;
        }
        bool ok = false;
        const quint32 v4 = c->peerAddress().toIPv4Address(&ok);  // ::ffff:a.b.c.d → a.b.c.d
        if (!ok || (v4 >> 24) == 127 || sent.contains(v4)) {
            continue;  // loopback (adb reverse): ATAK იმავე multicast-ს ლოკალურად იღებს
        }
        sent.insert(v4);
        const QHostAddress addr(v4);
        for (const QByteArray& xml : xmls) {
            (void)_udp.writeDatagram(xml, addr, kAtakUnicastPort);
        }
    }
}

void CotForwarder::_writeToClient(QTcpSocket* client, const QByteArray& line)
{
    if (!client || client->state() != QAbstractSocket::ConnectedState) {
        return;
    }
    if (client->bytesToWrite() > kMaxClientBacklogBytes) {
        // abort() → disconnected() → _onTcpDisconnected (removeAll + deleteLater)
        qWarning() << "DHGM: stalled plugin client dropped" << client->peerAddress().toString()
                   << "backlog" << client->bytesToWrite();
        client->abort();
        return;
    }
    client->write(line);
}

void CotForwarder::_broadcastJson(const QByteArray& line)
{
    // copy: abort()-ი sync-ურად disconnected-ს emit-ავს და _tcpClients-ს ცვლს
    const QList<QTcpSocket*> clients = _tcpClients;
    for (QTcpSocket* c : clients) {
        _writeToClient(c, line);
    }
}

void CotForwarder::_sendBridgeHello(QTcpSocket* client)
{
    QmlObjectListModel* vehicles = MultiVehicleManager::instance()->vehicles();
    QStringList ids;
    if (vehicles) {
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        for (int i = 0; i < vehicles->count(); ++i) {
            Vehicle* v = qobject_cast<Vehicle*>(vehicles->get(i));
            if (v && _vehicleActive(v, nowMs)) {
                ids << QString::number(v->id());
            }
        }
    }
    const QByteArray line = QStringLiteral(
        "{\"type\":\"bridge_hello\",\"version\":\"%1\",\"drones\":[%2]}\n")
        .arg(QString::fromUtf8(kBridgeVersion), ids.join(',')).toUtf8();
    _writeToClient(client, line);
}

void CotForwarder::_tick()
{
    QmlObjectListModel* vehicles = MultiVehicleManager::instance()->vehicles();
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (!vehicles) {
        // ვეჰიკლ-მენეჯერი ჯერ არ არის — heartbeat-ი მაინც (plugin-ი არ timeout-დეს)
        if (_tcpPort > 0 && !_tcpClients.isEmpty()) {
            _broadcastJson(QStringLiteral("{\"type\":\"bridge_heartbeat\",\"ts\":%1}\n")
                               .arg(nowMs / 1000.0, 0, 'f', 3).toUtf8());
        }
        return;
    }
    QSet<int> currentActive;
    QList<QByteArray> cots;
    cots.reserve(vehicles->count());
    int sent = 0;

    for (int i = 0; i < vehicles->count(); ++i) {
        Vehicle* v = qobject_cast<Vehicle*>(vehicles->get(i));
        if (!_vehicleActive(v, nowMs)) {
            continue;
        }
        currentActive.insert(v->id());
        cots.append(_buildCot(v, nowMs));
        if (_tcpPort > 0 && !_tcpClients.isEmpty()) {
            _broadcastJson(_buildJson(v, nowMs));
        }
        ++sent;
    }

    _sendCotMulticast(cots);
    _sendCotUnicast(cots);

    if (_tcpPort > 0 && !_tcpClients.isEmpty()) {
        for (int gone : _prevActiveSysids) {
            if (!currentActive.contains(gone)) {
                _broadcastJson(QStringLiteral("{\"type\":\"drone_gone\",\"sysid\":%1,\"reason\":\"stale\"}\n")
                                   .arg(gone).toUtf8());
            }
        }
        // keepalive — დრონ ყონ თუ არა (plugin read timeout = 5 წმ)
        _broadcastJson(QStringLiteral("{\"type\":\"bridge_heartbeat\",\"ts\":%1}\n")
                           .arg(nowMs / 1000.0, 0, 'f', 3).toUtf8());
    }

    _prevActiveSysids = currentActive;
    emit statusChanged(QStringLiteral("DHGM: %1 drone · %2 client")
                       .arg(sent).arg(_tcpClients.count()));
}

void CotForwarder::_onNewTcpConnection()
{
    while (_tcpServer.hasPendingConnections()) {
        QTcpSocket* c = _tcpServer.nextPendingConnection();
        if (!c) {
            continue;
        }
        if (!isLocalNetworkPeer(c->peerAddress())) {
            // telemetry (პოზიცია/სიმაღლე) მხოლოდ ლოკალურ ქსელში — უცხო IP ეგრევე წყდება.
            qWarning() << "DHGM: TCP კლიენტი უარყოფილია (არა-ლოკალური IP):" << c->peerAddress().toString();
            c->abort();
            c->deleteLater();
            continue;
        }
        if (_tcpClients.size() >= kMaxTcpClients) {
            qWarning() << "DHGM: TCP კლიენტი უარყოფილია (ლიმიტი" << kMaxTcpClients << "):" << c->peerAddress().toString();
            c->abort();
            c->deleteLater();
            continue;
        }
        c->setReadBufferSize(kClientReadLimit);
        c->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        // plugin-ი არაფერს აგზავნის; რაც მოვა, ვაგდებთ, რომ buffer არ გაიზარდოს.
        connect(c, &QTcpSocket::readyRead, c, [c]() { (void)c->readAll(); });
        connect(c, &QTcpSocket::disconnected, this, &CotForwarder::_onTcpDisconnected);
        _tcpClients.append(c);
        _sendBridgeHello(c);  // მხოლოდ ახალ კლიენტს
    }
}

void CotForwarder::_onTcpDisconnected()
{
    QTcpSocket* c = qobject_cast<QTcpSocket*>(sender());
    if (c) {
        _tcpClients.removeAll(c);
        c->deleteLater();
    }
}
