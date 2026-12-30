#include "MAVLinkLib.h"          // before the engine, as in all files that need both (engine.cmake)

#include "EngineParts.h"
#include "EngineTap.h"
#include "EngineTransport.h"

#include "Decoder.h"

#include "EngineHost.h"
#include "EngineLink.h"
#include "EngineLinks.h"
#include "QGCLoggingCategory.h"
#include "QGCNetworkHelper.h"
#ifndef QGC_NO_SERIAL_LINK
#include "QGCSerialPortInfo.h"
#include "SerialLink.h"
#endif

#include <QtNetwork/QHostInfo>

#include <algorithm>
#include <optional>

QGC_LOGGING_CATEGORY(EngineLinkLog, "DroneHub.EngineLink")

/// Used only there, and made here. It lives as long as something there still needs it
struct EngineLink::OnEngine
{
    std::optional<dh::Engine::LinkId> id;
    dh::Decoder decoder;                    ///< of what QGC sends. Its messages are laid out in memory another way than ours
    dh::Engine::Sent::Why why = dh::Engine::Sent::Why::Sent;        ///< of the last message: said when it changes
};

EngineLink::EngineLink(SharedLinkConfigurationPtr &config, EngineLinks &links)
    : LinkInterface(config)
    , _links(&links)
    , _ticket(links._add(this))
    , _onEngine(std::make_shared<OnEngine>())
{
}

EngineLink::~EngineLink()
{
    if (_links) {
        _links->_remove(_ticket);
    }
    (void) _post([on = _onEngine](EngineParts &parts) {
        if (on->id) {
            parts.engine.removeLink(*on->id);
        }
    });
}

bool EngineLink::_post(std::function<void(EngineParts &)> work)
{
    return _links && _links->_host.post(std::move(work));
}

bool EngineLink::isSecureConnection() const
{
#ifndef QGC_NO_SERIAL_LINK
    if (const auto *const serial = qobject_cast<const SerialConfiguration *>(_config.get())) {
        return serial->usbDirect();
    }
#endif
    return QGCNetworkHelper::isNetworkEthernet();
}

/// It never fails here: LinkManager has the link in its list only after this, and only then can it end as links do
bool EngineLink::_connect()
{
    const QStringList names = EngineTransport::namesToLookUp(*_config);
    _lookups = static_cast<int>(names.size());
    for (const QString &name : names) {
        (void) QHostInfo::lookupHost(name, this, [this, name](const QHostInfo &info) {
            for (const QHostAddress &address : info.addresses()) {
                if (address.protocol() == QAbstractSocket::IPv4Protocol) {
                    _addresses.insert(name, address.toString());
                    break;
                }
            }
            if (!_addresses.contains(name)) {
                _failed(tr("the address of \"%1\" was not found").arg(name));
            }
            if (--_lookups == 0) {
                _open();
            }
        });
    }
    if (names.isEmpty()) {
        (void) QMetaObject::invokeMethod(this, &EngineLink::_open, Qt::QueuedConnection);
    }
    return true;
}

void EngineLink::_open()
{
    if (_leaving) {
        return;
    }
    EngineLinks *const links = _links;
    const quint64 ticket = _ticket;
    EngineTap::Told told {
        .opened = [links, ticket]() { links->_tell(ticket, [](EngineLink &link) { link._hasOpened(); }); },
        .closed = [links, ticket](const QString &reason) {
            links->_tell(ticket, [reason](EngineLink &link) { link._hasClosed(reason); });
        },
        .received = [links, ticket](const QByteArray &data) {
            links->_tell(ticket, [data](EngineLink &link) { emit link.bytesReceived(&link, data); });
        },
        .sent = [links, ticket](const QByteArray &data) {
            links->_tell(ticket, [data](EngineLink &link) { emit link.bytesSent(&link, data); });
        },
    };
    const bool posted = _post([on = _onEngine, make = EngineTransport::maker(*_config, _addresses),
                                           told = std::move(told)](EngineParts &parts) {
        on->id = parts.engine.addLink(std::make_unique<EngineTap>(make(parts.loop), told));
    });
    if (!posted) {
        _hasClosed(tr("the engine is not running"));
    }
}

void EngineLink::disconnect()
{
    if (_leaving) {
        return;
    }
    _leaving = true;
    _connected = false;
    const bool posted = _post([on = _onEngine, links = _links.data(), ticket = _ticket](EngineParts &parts) {
        if (on->id) {
            parts.engine.removeLink(*on->id);
            on->id.reset();
        }
        links->_tell(ticket, [](EngineLink &link) { link._isGone(); });
    });
    if (!posted) {
        // Its links are closed. Later all the same: who calls this may still be using the link
        (void) QMetaObject::invokeMethod(this, &EngineLink::_isGone, Qt::QueuedConnection);
    }
}

void EngineLink::_isGone()
{
    if (_gone) {
        return;
    }
    _gone = true;
    emit disconnected();        // the last thing here: it may delete the link
}

void EngineLink::_hasOpened()
{
    if (_leaving) {
        return;
    }
    _said = false;
    if (!_everOpen) {
        _everOpen = true;
        _connected = true;
        emit connected();
    }
}

void EngineLink::_hasClosed(const QString &reason)
{
    if (_leaving) {
        return;
    }
    _failed(reason);
    // The user has asked for it and sees that it is not there. What is opened without being asked, and a port where vehicles
    // are waited for, stay until they can be opened
    bool stays = _everOpen || _config->isAutoConnect() || _config->type() == LinkConfiguration::TypeUdp;
#ifndef QGC_NO_SERIAL_LINK
    if (const auto *const serial = qobject_cast<const SerialConfiguration *>(_config.get()); serial && stays) {
        const QList<QGCSerialPortInfo> ports = QGCSerialPortInfo::availablePorts();
        stays = std::any_of(ports.begin(), ports.end(),
                            [serial](const QGCSerialPortInfo &port) { return port.systemLocation().trimmed() == serial->portName(); });
    }
#endif
    if (!stays) {
        disconnect();
    }
}

void EngineLink::_failed(const QString &reason)
{
    if (_said) {
        qCDebug(EngineLinkLog) << _config->name() << reason;
        return;
    }
    _said = true;
    qCWarning(EngineLinkLog) << _config->name() << reason;
    emit communicationError(tr("Link Error"), tr("Link %1: %2").arg(_config->name(), reason));
}

void EngineLink::_writeBytes(const QByteArray &bytes)
{
    if (!_connected) {
        return;
    }
    (void) _post([on = _onEngine, bytes, name = _config->name()](EngineParts &parts) {
        const std::span data(reinterpret_cast<const uint8_t *>(bytes.constData()), static_cast<size_t>(bytes.size()));
        on->decoder.feed(data, [&on, &parts, &name](const mavlink_message_t &message) {
            if (!on->id) {
                return;
            }
            const dh::Engine::Sent sent = parts.engine.sendOn(*on->id, message);
            if (sent.why != on->why && !sent) {
                qCWarning(EngineLinkLog) << name << "message" << message.msgid << "was not sent:" << sent.text();
            }
            on->why = sent.why;
        });
    });
}
