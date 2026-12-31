#pragma once

#include "LinkInterface.h"

#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QString>

#include <atomic>
#include <functional>
#include <memory>

struct EngineParts;
class EngineLinks;

/// A link to vehicles that the engine of DroneHub has open, as QGC sees it: what comes goes to QGC too, and what QGC sends
/// goes to the engine, which chooses the way and numbers it. Made by EngineLinks.
///
/// The engine opens it again whenever it closes, so for QGC it stays connected until somebody disconnects it, or its serial
/// port goes: two who open the same port would be in each other's way. Only a link that the user has asked for and that never
/// opened ends by itself, as always.
class EngineLink final : public LinkInterface
{
    Q_OBJECT

public:
    EngineLink(SharedLinkConfigurationPtr &config, EngineLinks &links);
    ~EngineLink() override;

    void disconnect() override;             ///< `disconnected` comes when the port is free
    bool isConnected() const override { return _connected; }
    bool isEngineLink() const override { return true; }
    bool isSecureConnection() const override;

private slots:
    void _writeBytes(const QByteArray &bytes) override;

private:
    friend class EngineLinks;
    friend class EngineState;
    struct OnEngine;

    bool _connect() override;
    void _open();
    bool _post(std::function<void(EngineParts &)> work);        ///< False: the engine does not run
    void _failed(const QString &reason);    ///< Says it once until it is open again

    // From the engine, on the thread of this object
    void _hasOpened();
    void _hasClosed(const QString &reason);
    void _isGone();

    const QPointer<EngineLinks> _links;     ///< null: at the exit of the app, when LinkManager goes after it
    const quint64 _ticket;                  ///< by which EngineLinks finds it: it may be gone when something comes
    std::shared_ptr<OnEngine> _onEngine;    ///< what of it is on the thread of the engine
    QHash<QString, QString> _addresses;     ///< of the host names
    int _lookups = 0;
    int _engineId = -1;                     ///< its number there, once it has one
    QString _reason;                        ///< why it is closed. Empty: it is open, or was not yet
    std::atomic<bool> _connected = false;
    bool _everOpen = false;
    bool _said = false;
    bool _leaving = false;
    bool _gone = false;
};
