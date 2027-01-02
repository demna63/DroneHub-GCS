#include "EngineTransport.h"

#include "Serial.h"
#include "Tcp.h"
#include "Udp.h"

#include "ElrsRates.h"
#include "LinkConfiguration.h"
#ifndef QGC_NO_SERIAL_LINK
#include "SerialLink.h"
#endif
#include "TCPLink.h"
#include "UDPLink.h"

#include <QtCore/QCoreApplication>
#include <QtNetwork/QHostAddress>

#include <vector>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("EngineTransport", text);
}

/// Empty: a name that has to be looked up
QString address(const UDPClient &client)
{
    if (client.hostname.isEmpty()) {
        return client.address.toString();
    }
    return QHostAddress(client.hostname).isNull() ? QString() : client.hostname;
}

}  // namespace

bool EngineTransport::forVehicles(const LinkConfiguration &config)
{
    switch (config.type()) {
#ifndef QGC_NO_SERIAL_LINK
    case LinkConfiguration::TypeSerial:
#endif
    case LinkConfiguration::TypeUdp:
    case LinkConfiguration::TypeTcp:
    case LinkConfiguration::TypeBluetooth:
        return !config.isForwarding();
    default:
        return false;
    }
}

QString EngineTransport::refusal(const LinkConfiguration &config)
{
    if (config.isHighLatency()) {
        return tr("High latency links do not work with the new engine yet.");
    }
    switch (config.type()) {
    case LinkConfiguration::TypeUdp:
    case LinkConfiguration::TypeTcp:
        return QString();
#ifndef QGC_NO_SERIAL_LINK
    case LinkConfiguration::TypeSerial: {
#ifdef Q_OS_ANDROID
        return tr("USB on Android does not work with the new engine yet.");
#else
        const auto &serial = static_cast<const SerialConfiguration &>(config);
        if (serial.dataBits() != QSerialPort::Data8 || serial.parity() != QSerialPort::NoParity
            || serial.stopBits() != QSerialPort::OneStop || serial.flowControl() != QSerialPort::NoFlowControl || serial.dtrForceLow()) {
            return tr("The new engine opens a serial port only with 8 data bits, no parity, 1 stop bit, no flow control and DTR on.");
        }
        return QString();
#endif
    }
#endif
    default:
        return tr("This kind of link does not work with the new engine yet.");
    }
}

QStringList EngineTransport::namesToLookUp(const LinkConfiguration &config)
{
    QStringList names;
    if (config.type() == LinkConfiguration::TypeUdp) {
        for (const auto &client : static_cast<const UDPConfiguration &>(config).targetHosts()) {
            if (address(*client).isEmpty() && !names.contains(client->hostname)) {
                names.append(client->hostname);
            }
        }
    }
    return names;
}

uint32_t EngineTransport::bytesPerSecond(const LinkConfiguration &config)
{
    return ElrsRates::bytesPerSecond(config.elrsRate());
}

EngineTransport::Maker EngineTransport::maker(const LinkConfiguration &config, const QHash<QString, QString> &addresses)
{
    switch (config.type()) {
    case LinkConfiguration::TypeUdp: {
        const auto &udp = static_cast<const UDPConfiguration &>(config);
        std::vector<dh::Udp::Address> targets;
        for (const auto &client : udp.targetHosts()) {
            const QString known = address(*client);
            const QString ip = known.isEmpty() ? addresses.value(client->hostname) : known;
            if (!ip.isEmpty()) {
                targets.push_back({ip.toStdString(), client->port});
            }
        }
        return [port = udp.localPort(), targets = std::move(targets)](asio::io_context &loop) -> std::unique_ptr<dh::Transport> {
            return std::make_unique<dh::Udp>(loop, port, targets);
        };
    }
    case LinkConfiguration::TypeTcp: {
        const auto &tcp = static_cast<const TCPConfiguration &>(config);
        return [host = tcp.host().toStdString(), port = tcp.port()](asio::io_context &loop) -> std::unique_ptr<dh::Transport> {
            return std::make_unique<dh::Tcp>(loop, host, port);
        };
    }
#if !defined(QGC_NO_SERIAL_LINK) && !defined(Q_OS_ANDROID)
    case LinkConfiguration::TypeSerial: {
        const auto &serial = static_cast<const SerialConfiguration &>(config);
        return [port = serial.portName().toStdString(), baud = static_cast<unsigned>(serial.baud())](asio::io_context &loop)
                   -> std::unique_ptr<dh::Transport> { return std::make_unique<dh::Serial>(loop, port, baud); };
    }
#endif
    default:
        return {};
    }
}
