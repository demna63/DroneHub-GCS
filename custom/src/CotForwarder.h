/****************************************************************************
 * DHGM ინტეგრაცია — CotForwarder
 *
 * DroneHub GCS-ის შიდა მოდული, რომელიც ცალკე Python bridge-ს ცვლის: GCS-ის
 * ვეჰიკლების ტელემეტრიას პირდაპირ გარდაქმნის Cursor-on-Target-ად (DHGM
 * multicast-ისთვის) და JSON-ად (DHGM plugin-ის TCP პანელისთვის).
 *
 * ფორმატები იდენტურია `DHGM/bridge/dhgm_bridge.py` + `plugin_json.py`-ს:
 *   CoT:  uid "DHGM.<id>", callsign "DH-<id>", type a-f-A-M-F-Q,
 *         multicast 239.2.3.1:6969
 *   JSON: {"type":"telemetry", sysid, lat, lon, alt_agl_m, speed_mps, ...}
 *         TCP :8790 (newline-delimited)
 *   keepalive: {"type":"bridge_heartbeat","ts":...} ყოველ tick-ზე — DHGM plugin
 *         (v0.3.0+) 5 წმ სიჩუმეს კავშირის გაწყვეტად ათვლის.
 *   bridge_hello: მხოლოდ ახალ კლიენტს, accept-ისთანავე.
 *   rc_rssi_pct: RC link (Vehicle::rcRSSI — RC_CHANNELS.rssi, low-pass 0..100 %).
 *         ExpressLRS/CRSF: PX4 — LQ; ArduPilot — RSSI ან LQ (RC_OPTIONS bit 10).
 *
 * CoT socket bind-დება (setMulticastInterface() unbound socket-ზე არ მუშაობს).
 * CoT-ის მიწოდება: multicast **ყოველ** შესაფერის ინტერფეისზე (macOS-ზე default route
 * შეიძლება VPN/virtual NIC-ზე გადიოდეს და მარკერი ტელეფონამდე არ აღწევდეს) **პლუს**
 * unicast პანელის TCP-კლიენტების IP-ებზე ATAK-ის SA პორტზე ({@link #kAtakUnicastPort}) —
 * ქსელებ, სადაც multicast იფილტრება, ასე მაინც მუშაობს.
 *
 * Backpressure: კლიენტი, რომლის write buffer > kMaxClientBacklogBytes (ტელეფონი
 * ძილში / Wi-Fi drop), abort-დება — QTcpSocket-ის buffer სხვა შემთხვევაში
 * უსასრულოდ იზრდება.
 *
 * ჩართვა: Settings → DHGM forwarding (CustomOptions). "no hard-fork" —
 * ცალკე ფაილები custom/src/-ში, core უცვლელი.
 ****************************************************************************/
#pragma once

#include <QObject>
#include <QTimer>
#include <QUdpSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QList>
#include <QString>
#include <QHash>
#include <QSet>

class Vehicle;

class CotForwarder : public QObject
{
    Q_OBJECT
public:
    explicit CotForwarder(QObject* parent = nullptr);
    ~CotForwarder() override;

    /// ჩართვა/გამორთვა (Settings-იდან). ჩართვისას იწყებს multicast + TCP server-ს.
    void setEnabled(bool enabled);
    bool enabled() const { return _enabled; }
    /// Why the plugin gets no data, for the settings page; empty when all is well
    QString problem() const { return _problem; }

    /// კონფიგურაცია (default-ები Python bridge-ის იდენტური).
    void setCotMulticast(const QString& hostPort);   ///< "239.2.3.1:6969"
    void setPluginTcpPort(quint16 port);              ///< 8790 (0 = გამორთული)
    void setRateHz(double hz);                        ///< default 1.0
    void setStaleSeconds(double s);                   ///< default 10.0

signals:
    void problemChanged();

private slots:
    void _tick();                                     ///< rate-ზე: ყველა ვეჰიკლი → CoT+JSON
    void _onNewTcpConnection();
    void _onTcpDisconnected();

private:
    QByteArray _buildCot(Vehicle* v, qint64 nowMs) const;
    QByteArray _buildJson(Vehicle* v, qint64 nowMs) const;
    void       _sendCotMulticast(const QList<QByteArray>& xmls);
    void       _sendCotUnicast(const QList<QByteArray>& xmls);
    static QList<QNetworkInterface> _multicastInterfaces();
    void       _broadcastJson(const QByteArray& line);
    void       _sendBridgeHello(QTcpSocket* client);
    void       _writeToClient(QTcpSocket* client, const QByteArray& line);
    bool       _listenTcp();
    void _setProblem(const QString& problem);
    bool       _vehicleActive(Vehicle* v, qint64 nowMs) const;
    static QString _gpsFixName(int fixType);
    static double  _courseDeg(Vehicle* v);
    static int     _rssiDbm(Vehicle* v);
    static int     _rcRssiPct(Vehicle* v);           ///< RC link 0..100 % (ELRS/CRSF LQ), -1 = unknown

    /// ATAK-ის unicast SA პორტი (mesh multicast-ის გარდა).
    static constexpr quint16 kAtakUnicastPort = 4242;

    bool         _enabled = false;
    QTimer       _timer;
    QUdpSocket   _udp;
    QTcpServer   _tcpServer;
    QList<QTcpSocket*> _tcpClients;
    QSet<int>    _prevActiveSysids;

    QHostAddress _cotAddr = QHostAddress(QStringLiteral("239.2.3.1"));
    quint16      _cotPort = 6969;
    quint16      _tcpPort = 8790;
    QString      _problem;
    double       _rateHz = 1.0;
    double       _staleS = 10.0;
    QString      _prefix = QStringLiteral("DH");
};
