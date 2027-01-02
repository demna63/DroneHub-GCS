#include "MAVLinkLib.h"          // before the engine, as in all files that need both (engine.cmake)

#include "EngineParts.h"
#include "EngineTap.h"
#include "EngineTransport.h"

#include "Decoder.h"

#include "EngineHost.h"
#include "EngineLink.h"
#include "EngineLinks.h"
#include "EngineUnsent.h"
#include "QGCLoggingCategory.h"
#include "QGCNetworkHelper.h"
#ifndef QGC_NO_SERIAL_LINK
#include "QGCSerialPortInfo.h"
#include "SerialLink.h"
#endif

#include <QtNetwork/QHostInfo>

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string_view>

QGC_LOGGING_CATEGORY(EngineLinkLog, "DroneHub.EngineLink")

/// Used only there, and made here. It lives as long as something there still needs it
struct EngineLink::OnEngine
{
    std::optional<dh::Engine::LinkId> id;
    dh::Decoder decoder;                    ///< of what QGC sends. Its messages are laid out in memory another way than ours
    std::map<int, dh::Engine::Sent::Why> refused;       ///< by vehicle, 0: to all; why the last one to it was not sent
    std::set<std::string_view> beside;      ///< EngineLinks::besideEngine(), said already
};

namespace {

/// The app asks for these by itself, or sends them again and again
bool isAsked(int command)
{
    switch (command) {
    case MAV_CMD_DO_MOUNT_CONTROL:
    case MAV_CMD_DO_GIMBAL_MANAGER_PITCHYAW:
    case MAV_CMD_GET_HOME_POSITION:
    case MAV_CMD_SET_MESSAGE_INTERVAL:
    case MAV_CMD_REQUEST_MESSAGE:
    case MAV_CMD_REQUEST_PROTOCOL_VERSION:
    case MAV_CMD_REQUEST_AUTOPILOT_CAPABILITIES:
    case MAV_CMD_REQUEST_CAMERA_INFORMATION:
    case MAV_CMD_REQUEST_CAMERA_SETTINGS:
    case MAV_CMD_REQUEST_STORAGE_INFORMATION:
    case MAV_CMD_REQUEST_CAMERA_CAPTURE_STATUS:
    case MAV_CMD_REQUEST_VIDEO_STREAM_INFORMATION:
    case MAV_CMD_REQUEST_VIDEO_STREAM_STATUS:
        return false;
    default:
        return true;
    }
}

int targetOf(const mavlink_message_t &message)
{
    const mavlink_msg_entry_t *const entry = mavlink_get_msg_entry(message.msgid);
    // Zeros at the end are cut off
    return entry && (entry->flags & MAV_MSG_ENTRY_FLAG_HAVE_TARGET_SYSTEM) && entry->target_system_ofs < message.len
        ? static_cast<uint8_t>(_MAV_PAYLOAD(&message)[entry->target_system_ofs]) : 0;
}

EngineUnsent unsentOf(const mavlink_message_t &message, EngineUnsent::Why why)
{
    EngineUnsent unsent {.why = why, .vehicle = targetOf(message), .message = message.msgid};
    switch (message.msgid) {
    case MAVLINK_MSG_ID_COMMAND_LONG: {
        mavlink_command_long_t command;
        mavlink_msg_command_long_decode(&message, &command);
        unsent.command = command.command;
        unsent.asked = isAsked(command.command);
        unsent.emergencyStop = command.command == MAV_CMD_COMPONENT_ARM_DISARM && command.param1 == 0.0f && command.param2 == 21196.0f;
        break;
    }
    case MAVLINK_MSG_ID_COMMAND_INT:
        unsent.command = mavlink_msg_command_int_get_command(&message);
        unsent.asked = isAsked(unsent.command);
        break;
    case MAVLINK_MSG_ID_SET_MODE:
    case MAVLINK_MSG_ID_SET_POSITION_TARGET_LOCAL_NED:
    case MAVLINK_MSG_ID_SET_POSITION_TARGET_GLOBAL_INT:
        unsent.asked = true;
        break;
    // 2: go there now, 3: at this height. Else it is one of a plan, whose upload says itself that it has failed
    case MAVLINK_MSG_ID_MISSION_ITEM:
        unsent.asked = mavlink_msg_mission_item_get_current(&message) > 1;
        break;
    case MAVLINK_MSG_ID_MISSION_ITEM_INT:
        unsent.asked = mavlink_msg_mission_item_int_get_current(&message) > 1;
        break;
    default:
        break;
    }
    return unsent;
}

/// Its name when only the engine may send it: parameters, plans, to arm, to disarm and the mode. Else null
const char *onlyOfTheEngine(const mavlink_message_t &message)
{
    const auto commandOf = [](int command, bool emergencyStop) -> const char * {
        switch (command) {
        case MAV_CMD_COMPONENT_ARM_DISARM:
            return emergencyStop ? nullptr : "MAV_CMD_COMPONENT_ARM_DISARM";
        case MAV_CMD_DO_SET_MODE:
            return "MAV_CMD_DO_SET_MODE";
        // To take off with a vehicle that is armed, and to start the mission, QGC sends by itself: EngineCommands::orderCommand()
        default:
            return nullptr;
        }
    };
    switch (message.msgid) {
    case MAVLINK_MSG_ID_PARAM_REQUEST_READ:
        return "PARAM_REQUEST_READ";
    case MAVLINK_MSG_ID_PARAM_REQUEST_LIST:
        return "PARAM_REQUEST_LIST";
    case MAVLINK_MSG_ID_PARAM_SET:
        return "PARAM_SET";
    case MAVLINK_MSG_ID_MISSION_REQUEST_LIST:
        return "MISSION_REQUEST_LIST";
    case MAVLINK_MSG_ID_MISSION_REQUEST:
    case MAVLINK_MSG_ID_MISSION_REQUEST_INT:
        return "MISSION_REQUEST";
    case MAVLINK_MSG_ID_MISSION_COUNT:
        return "MISSION_COUNT";
    case MAVLINK_MSG_ID_MISSION_CLEAR_ALL:
        return "MISSION_CLEAR_ALL";
    case MAVLINK_MSG_ID_MISSION_WRITE_PARTIAL_LIST:
        return "MISSION_WRITE_PARTIAL_LIST";
    case MAVLINK_MSG_ID_MISSION_ACK:
        return "MISSION_ACK";
    // 2 and 3 are no part of a plan: unsentOf()
    case MAVLINK_MSG_ID_MISSION_ITEM:
        return mavlink_msg_mission_item_get_current(&message) > 1 ? nullptr : "MISSION_ITEM";
    case MAVLINK_MSG_ID_MISSION_ITEM_INT:
        return mavlink_msg_mission_item_int_get_current(&message) > 1 ? nullptr : "MISSION_ITEM_INT";
    case MAVLINK_MSG_ID_SET_MODE:
        return "SET_MODE";
    case MAVLINK_MSG_ID_COMMAND_LONG:
        return commandOf(mavlink_msg_command_long_get_command(&message), unsentOf(message, {}).emergencyStop);
    case MAVLINK_MSG_ID_COMMAND_INT:
        return commandOf(mavlink_msg_command_int_get_command(&message), false);
    default:
        return nullptr;
    }
}

EngineUnsent::Why whyOf(dh::Engine::Sent::Why why)
{
    using Why = dh::Engine::Sent::Why;
    switch (why) {
    case Why::TwoAddresses:
        return EngineUnsent::Why::TwoAddresses;
    case Why::SameId:
        return EngineUnsent::Why::SameId;
    case Why::NoVehicle:
        return EngineUnsent::Why::NoVehicle;
    case Why::LinkClosed:
        return EngineUnsent::Why::LinkClosed;
    case Why::UnknownMessage:
        return EngineUnsent::Why::UnknownMessage;
    case Why::Sent:
    case Why::Refused:
        break;
    }
    return EngineUnsent::Why::Refused;
}

std::span<const uint8_t> spanOf(const QByteArray &bytes)
{
    return {reinterpret_cast<const uint8_t *>(bytes.constData()), static_cast<size_t>(bytes.size())};
}

}  // namespace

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
                                           told = std::move(told), links, ticket](EngineParts &parts) {
        on->id = parts.engine.addLink(std::make_unique<EngineTap>(make(parts.loop), told));
        links->_tell(ticket, [id = *on->id](EngineLink &link) { link._engineId = id; });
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
    _reason.clear();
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
    _reason = reason;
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
    if (!_links) {
        return;
    }
    const auto unsaid = [links = _links.data()](const QByteArray &what, EngineUnsent::Why why) {
        dh::Decoder decoder;            // the other one belongs to the thread of the engine
        decoder.feed(spanOf(what), [links, why](const mavlink_message_t &message) { links->_unsent.say(unsentOf(message, why)); });
    };
    EngineHost &host = _links->_host;
    const bool posted = host.postOrder([on = _onEngine, links = _links.data(), ticket = _ticket, bytes, name = _config->name()](EngineParts &parts) {
        const auto tell = [links, ticket](const EngineUnsent &unsent) {
            links->_tell(ticket, [links, unsent](EngineLink &) { links->_unsent.say(unsent); });
        };
        const uint64_t skipped = on->decoder.skippedBytes();
        on->decoder.feed(spanOf(bytes), [&on, &parts, &name, &tell, links, ticket](const mavlink_message_t &message) {
            if (!on->id) {
                return;
            }
            if (const char *const what = onlyOfTheEngine(message); what && on->beside.insert(what).second) {
                qCWarning(EngineLinkLog) << name << "QGC itself has sent" << what << "beside the engine";
                links->_tell(ticket, [links, what](EngineLink &) {
                    if (!links->_besideEngine.contains(QLatin1String(what))) {
                        links->_besideEngine.append(QLatin1String(what));
                    }
                });
            }
            const dh::Engine::Sent sent = parts.engine.sendOn(*on->id, message);
            const int target = targetOf(message);
            if (sent) {
                (void) on->refused.erase(target);
                return;
            }
            const auto [last, first] = on->refused.try_emplace(target, sent.why);
            const bool isNew = first || last->second != sent.why;
            last->second = sent.why;
            if (isNew) {
                qCWarning(EngineLinkLog) << name << "message" << message.msgid << "was not sent:" << sent.text();
            }
            if (const EngineUnsent unsent = unsentOf(message, whyOf(sent.why)); isNew || unsent.asked) {
                tell(unsent);
            }
        });
        if (on->decoder.skippedBytes() != skipped) {
            // QGC writes whole messages, so it is one that this decoder does not know. MAVLink 2: the number is in bytes 7 to 9
            EngineUnsent unsent {.why = EngineUnsent::Why::UnknownMessage};
            if (const auto data = spanOf(bytes); data.size() > 9 && data[0] == MAVLINK_STX) {
                unsent.message = data[7] | data[8] << 8 | data[9] << 16;
            }
            qCWarning(EngineLinkLog) << name << "message" << unsent.message << "was not sent: it is not known";
            tell(unsent);
        }
    }, [links = _links.data(), ticket = _ticket, bytes, unsaid]() {
        links->_tell(ticket, [bytes, unsaid](EngineLink &) { unsaid(bytes, EngineUnsent::Why::NotAnswering); });
    });
    if (!posted) {
        unsaid(bytes, host.state() == EngineHost::State::Running ? EngineUnsent::Why::NotAnswering : EngineUnsent::Why::NotRunning);
    }
}
