#pragma once

#include <QtCore/QCoreApplication>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QUdpSocket>

/// A UDP port for a link that is opened a little later. Until then nobody holds it, so it must be none that the system gives to the
/// next socket that asks for any port (Linux from 32768, macOS and Windows from 49152): another program or a Drone of the same test
/// would get it (#346). Each process begins somewhere else, and gives each port only once in 10000
inline quint16 freePort()
{
    constexpr int kFirst = 20000;
    constexpr int kCount = 10000;
    static int next = static_cast<int>(QCoreApplication::applicationPid() * 101 % kCount);
    for (int tried = 0; tried < kCount; ++tried) {
        const quint16 port = static_cast<quint16>(kFirst + next);
        next = (next + 1) % kCount;
        QUdpSocket socket;
        if (socket.bind(QHostAddress::AnyIPv4, port, QAbstractSocket::DontShareAddress)) {     // as the link opens it
            return port;
        }
    }
    return 0;
}
