#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QVariantList>
#include <QtNetwork/QLocalServer>

#include "McpProtocol.h"

class QLocalSocket;

/// Lets programs on this computer, under this user account, talk MCP to the app.
///
/// A local socket (a named pipe on Windows), not a network port: nothing outside this computer can
/// reach it, no other user account can open it, and no web page can call it. One JSON message per line.
/// The Claude Desktop extension (res/claude) carries the lines between Claude and the socket.
///
/// Every tool call goes to the activity list and to the activity file. Main thread only.
class McpServer : public QObject
{
    Q_OBJECT
public:
    /// @param address socket to use; empty = defaultAddress()
    explicit McpServer(McpProtocol *protocol, const QString &activityFile, const QString &address = QString(), QObject *parent = nullptr);
    ~McpServer() override;

    /// Same rule as in res/claude/server/index.js
    static QString defaultAddress();

    void setEnabled(bool enabled);
    bool listening() const { return _server.isListening(); }
    int clientCount() const { return static_cast<int>(_clients.count()); }
    /// Why it does not listen although it is enabled; empty otherwise
    QString problem() const { return _problem; }
    /// Newest first: [{ time, tool, error }]
    QVariantList activity() const { return _activity; }

signals:
    void changed();

private:
    void _start();
    void _stop();
    void _accept();
    void _read(QLocalSocket *client);
    void _remember(const McpProtocol::Call &call);

    static constexpr qsizetype  kMaxLine = 1024 * 1024;
    static constexpr int        kMaxClients = 4;
    static constexpr int        kMaxActivity = 50;
    static constexpr qint64     kMaxActivityFile = 1024 * 1024;

    McpProtocol            *_protocol;
    QString                 _activityFile;
    QString                 _address;
    QLocalServer            _server;
    QList<QLocalSocket*>    _clients;
    QString                 _problem;
    QVariantList            _activity;
};
