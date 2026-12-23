#include "McpServer.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtNetwork/QLocalSocket>

McpServer::McpServer(McpProtocol *protocol, const QString &activityFile, const QString &address, QObject *parent)
    : QObject(parent)
    , _protocol(protocol)
    , _activityFile(activityFile)
    , _address(address.isEmpty() ? defaultAddress() : address)
{
    _server.setSocketOptions(QLocalServer::UserAccessOption);
    _server.setMaxPendingConnections(kMaxClients);
    connect(&_server, &QLocalServer::newConnection, this, &McpServer::_accept);
}

McpServer::~McpServer()
{
    _stop();
}

QString McpServer::defaultAddress()
{
#ifdef Q_OS_WIN
    return QStringLiteral("\\\\.\\pipe\\dronehub-gcs-claude-%1").arg(qEnvironmentVariable("USERNAME").toLower());
#else
    return QDir::homePath() + QStringLiteral("/.dronehub-gcs/claude.sock");
#endif
}

void McpServer::setEnabled(bool enabled)
{
    if (enabled == _server.isListening()) {
        return;
    }
    if (enabled) {
        _start();
    } else {
        _stop();
        _problem.clear();
    }
    emit changed();
}

void McpServer::_start()
{
    // A second copy of the app must not take the socket away from the first one
    QLocalSocket probe;
    probe.connectToServer(_address);
    if (probe.waitForConnected(200)) {
        _problem = tr("Another copy of the app is already connected to Claude");
        return;
    }
#ifndef Q_OS_WIN
    const QString folder = QFileInfo(_address).absolutePath();
    if (!QDir().mkpath(folder)
            || !QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
        _problem = tr("Cannot create %1").arg(folder);
        return;
    }
#endif
    QLocalServer::removeServer(_address);   // left over after a crash
    _problem = _server.listen(_address) ? QString() : _server.errorString();
}

void McpServer::_stop()
{
    _server.close();
    const QList<QLocalSocket*> clients = std::exchange(_clients, {});
    for (QLocalSocket *client : clients) {
        client->disconnect(this);
        client->abort();
        client->deleteLater();
    }
}

void McpServer::_accept()
{
    while (QLocalSocket *client = _server.nextPendingConnection()) {
        if (_clients.count() >= kMaxClients) {
            client->abort();
            client->deleteLater();
            continue;
        }
        _clients.append(client);
        connect(client, &QLocalSocket::readyRead, this, [this, client]() { _read(client); });
        connect(client, &QLocalSocket::disconnected, this, [this, client]() {
            _clients.removeOne(client);
            client->deleteLater();
            emit changed();
        });
        emit changed();
        _read(client);  // bytes that came with the connection
    }
}

void McpServer::_read(QLocalSocket *client)
{
    while (client->canReadLine()) {
        const QByteArray line = client->readLine().trimmed();
        if (line.isEmpty()) {
            continue;
        }
        McpProtocol::Call call;
        const QByteArray answer = _protocol->handle(line, &call);
        if (!answer.isEmpty()) {
            client->write(answer + '\n');
        }
        if (!call.tool.isEmpty()) {
            _remember(call);
        }
    }
    if (client->bytesAvailable() > kMaxLine) {
        client->abort();    // no line end in sight
    }
}

void McpServer::_remember(const McpProtocol::Call &call)
{
    const QDateTime now = QDateTime::currentDateTime();
    _activity.prepend(QVariantMap{
        { QStringLiteral("time"), now.toString(QStringLiteral("HH:mm:ss")) },
        { QStringLiteral("tool"), call.tool },
        { QStringLiteral("error"), call.error },
    });
    while (_activity.count() > kMaxActivity) {
        _activity.removeLast();
    }

    if (!_activityFile.isEmpty()) {
        if (QFileInfo(_activityFile).size() > kMaxActivityFile) {
            const QString old = _activityFile + QStringLiteral(".1");
            QFile::remove(old);
            QFile::rename(_activityFile, old);
        }
        QFile file(_activityFile);
        if (file.open(QIODevice::Append | QIODevice::Text)) {
            QString error = call.error;
            file.write(QStringLiteral("%1\t%2\t%3\n").arg(now.toString(Qt::ISODate), call.tool,
                                                          error.isEmpty() ? QStringLiteral("ok") : error.replace(QLatin1Char('\n'), QLatin1Char(' '))).toUtf8());
        }
    }
    emit changed();
}
