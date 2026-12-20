#include "ForwarderUtils.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtTest/QTest>

using namespace DroneHub::ForwarderUtils;

class tst_ForwarderUtils : public QObject
{
    Q_OBJECT

private slots:
    void isLocalNetworkPeer_data();
    void isLocalNetworkPeer();
    void jsonEscape_roundTrip_data();
    void jsonEscape_roundTrip();
    void cotTime();
    void parseMulticastHostPort_data();
    void parseMulticastHostPort();
    void validateHttpsUrl_data();
    void validateHttpsUrl();
    void normalizeMavlinkForwardHost_data();
    void normalizeMavlinkForwardHost();
};

void tst_ForwarderUtils::isLocalNetworkPeer_data()
{
    QTest::addColumn<QString>("address");
    QTest::addColumn<bool>("local");

    QTest::newRow("loopback")        << "127.0.0.1"         << true;
    QTest::newRow("10/8")            << "10.20.30.40"       << true;
    QTest::newRow("172.16/12 low")   << "172.16.0.1"        << true;
    QTest::newRow("172.16/12 high")  << "172.31.255.254"    << true;
    QTest::newRow("172.15 outside")  << "172.15.0.1"        << false;
    QTest::newRow("172.32 outside")  << "172.32.0.1"        << false;
    QTest::newRow("192.168/16")      << "192.168.1.10"      << true;
    QTest::newRow("link-local")      << "169.254.3.4"       << true;
    QTest::newRow("public")          << "8.8.8.8"           << false;
    QTest::newRow("CGNAT")           << "100.64.0.1"        << false;
    QTest::newRow("v4-mapped local") << "::ffff:192.168.0.5" << true;
    QTest::newRow("v4-mapped public")<< "::ffff:1.1.1.1"    << false;
    QTest::newRow("native IPv6")     << "fe80::1"           << false;
}

void tst_ForwarderUtils::isLocalNetworkPeer()
{
    QFETCH(QString, address);
    QFETCH(bool, local);
    QCOMPARE(DroneHub::ForwarderUtils::isLocalNetworkPeer(QHostAddress(address)), local);
}

void tst_ForwarderUtils::jsonEscape_roundTrip_data()
{
    QTest::addColumn<QString>("input");
    QTest::newRow("plain")     << QStringLiteral("Position");
    QTest::newRow("quote")     << QStringLiteral("Mode \"X\"");
    QTest::newRow("backslash") << QStringLiteral("a\\b");
    QTest::newRow("newline")   << QStringLiteral("line1\nline2\r\t");
    QTest::newRow("control")   << QString(QChar(0x01)) + QChar(0x1f);
    QTest::newRow("georgian")  << QStringLiteral("პოზიცია");
}

void tst_ForwarderUtils::jsonEscape_roundTrip()
{
    QFETCH(QString, input);
    const QByteArray doc = QStringLiteral("{\"v\":\"%1\"}").arg(jsonEscape(input)).toUtf8();
    QJsonParseError err{};
    const QJsonDocument parsed = QJsonDocument::fromJson(doc, &err);
    QCOMPARE(err.error, QJsonParseError::NoError);
    QCOMPARE(parsed.object().value(QStringLiteral("v")).toString(), input);
}

void tst_ForwarderUtils::cotTime()
{
    // 2026-12-19T20:00:00.123Z
    const qint64 ms = 1797710400123LL;
    QCOMPARE(DroneHub::ForwarderUtils::cotTime(ms), QStringLiteral("2026-12-19T20:00:00.12Z"));
    QCOMPARE(DroneHub::ForwarderUtils::cotTime(0), QStringLiteral("1970-01-01T00:00:00.00Z"));
}

void tst_ForwarderUtils::parseMulticastHostPort_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<bool>("ok");
    QTest::addColumn<QString>("addr");
    QTest::addColumn<int>("port");

    QTest::newRow("default")      << "239.2.3.1:6969"   << true  << "239.2.3.1" << 6969;
    QTest::newRow("whitespace")   << " 239.2.3.1:6969 " << true  << "239.2.3.1" << 6969;
    QTest::newRow("unicast")      << "192.168.1.5:6969" << false << "" << 0;
    QTest::newRow("no port")      << "239.2.3.1"        << false << "" << 0;
    QTest::newRow("port 0")       << "239.2.3.1:0"      << false << "" << 0;
    QTest::newRow("port too big") << "239.2.3.1:70000"  << false << "" << 0;
    QTest::newRow("garbage port") << "239.2.3.1:abc"    << false << "" << 0;
    QTest::newRow("hostname")     << "example.com:6969" << false << "" << 0;
    QTest::newRow("empty")        << ""                 << false << "" << 0;
}

void tst_ForwarderUtils::parseMulticastHostPort()
{
    QFETCH(QString, input);
    QFETCH(bool, ok);
    QFETCH(QString, addr);
    QFETCH(int, port);

    QHostAddress outAddr(QStringLiteral("239.9.9.9"));
    quint16 outPort = 1234;
    QCOMPARE(DroneHub::ForwarderUtils::parseMulticastHostPort(input, outAddr, outPort), ok);
    if (ok) {
        QCOMPARE(outAddr, QHostAddress(addr));
        QCOMPARE(int(outPort), port);
    } else {
        // outputs untouched on failure
        QCOMPARE(outAddr, QHostAddress(QStringLiteral("239.9.9.9")));
        QCOMPARE(int(outPort), 1234);
    }
}

void tst_ForwarderUtils::validateHttpsUrl_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<bool>("valid");

    QTest::newRow("default")    << "https://api.dronehub.ge/v1/telemetry" << true;
    QTest::newRow("upper")      << "HTTPS://api.dronehub.ge/v1"           << true;
    QTest::newRow("whitespace") << "  https://api.dronehub.ge  "          << true;
    QTest::newRow("http")       << "http://api.dronehub.ge/v1/telemetry"  << false;
    QTest::newRow("no host")    << "https:///v1"                          << false;
    QTest::newRow("ftp")        << "ftp://api.dronehub.ge"                << false;
    QTest::newRow("relative")   << "api.dronehub.ge/v1"                   << false;
    QTest::newRow("empty")      << ""                                     << false;
}

void tst_ForwarderUtils::validateHttpsUrl()
{
    QFETCH(QString, input);
    QFETCH(bool, valid);
    QCOMPARE(DroneHub::ForwarderUtils::validateHttpsUrl(input).isValid(), valid);
}

void tst_ForwarderUtils::normalizeMavlinkForwardHost_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<QString>("expected");
    QTest::addColumn<bool>("valid");

    QTest::newRow("bare port (the field bug)") << "14445"              << "localhost:14445"     << true;
    QTest::newRow("bare port, spaces")         << "  14550 "           << "localhost:14550"     << true;
    QTest::newRow("upstream default")          << "localhost:14445"    << "localhost:14445"     << true;
    QTest::newRow("ip:port")                   << "192.168.1.20:14550" << "192.168.1.20:14550"  << true;
    QTest::newRow("host:port, spaces")         << " gcs.local : 14550" << "gcs.local:14550"     << true;
    QTest::newRow("host only -> default port") << "192.168.1.20"       << "192.168.1.20:14445"  << true;
    QTest::newRow("empty")                     << ""                   << ""                    << true;
    QTest::newRow("port 0")                    << "0"                  << "0"                   << false;
    QTest::newRow("port too big")              << "70000"              << "70000"               << false;
    QTest::newRow("host:0")                    << "localhost:0"        << "localhost:0"         << false;
    QTest::newRow("host:text")                 << "localhost:abc"      << "localhost:abc"       << false;
    QTest::newRow("missing host")              << ":14445"             << ":14445"              << false;
    QTest::newRow("ipv6-ish")                  << "::1:14445"          << "::1:14445"           << false;
}

void tst_ForwarderUtils::normalizeMavlinkForwardHost()
{
    QFETCH(QString, input);
    QFETCH(QString, expected);
    QFETCH(bool, valid);

    bool ok = !valid;
    QCOMPARE(DroneHub::ForwarderUtils::normalizeMavlinkForwardHost(input, &ok), expected);
    QCOMPARE(ok, valid);
}

QTEST_GUILESS_MAIN(tst_ForwarderUtils)
#include "tst_ForwarderUtils.moc"
