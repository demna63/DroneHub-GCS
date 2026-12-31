#pragma once

// Only for the .cc files of this folder, as EngineParts.h

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "Transport.h"

/// Stands between the engine and a transport of any kind, and tells what goes through: QGC reads the same bytes, and its log
/// has what the engine has sent too. On the thread of the engine, as all of it
class EngineTap final : public dh::Transport, private dh::Transport::Handler
{
public:
    struct Told
    {
        std::function<void()> opened;
        std::function<void(QString reason)> closed;         ///< also when it could not be opened: the engine tries again
        std::function<void(QByteArray data)> received;
        std::function<void(QByteArray data)> sent;          ///< to each address once
    };

    EngineTap(std::unique_ptr<dh::Transport> transport, Told told) : _transport(std::move(transport)), _told(std::move(told)) {}

    void open(dh::Transport::Handler &handler) override
    {
        _handler = &handler;
        _transport->open(*this);
    }
    bool send(std::span<const uint8_t> data, Peer to) override { return _tell(_transport->send(data, to), data); }
    bool sendVital(std::span<const uint8_t> data, Peer to) override { return _tell(_transport->sendVital(data, to), data); }
    bool sendFirst(std::span<const uint8_t> data, Peer to) override { return _tell(_transport->sendFirst(data, to), data); }
    void forget(Peer peer) override { _transport->forget(peer); }
    void close() override { _transport->close(); }

private:
    void opened() override
    {
        _told.opened();
        _handler->opened();
    }
    void received(std::span<const uint8_t> data, Peer from) override
    {
        _told.received(_bytes(data));
        _handler->received(data, from);
    }
    void closed(const std::string &reason) override
    {
        _told.closed(QString::fromUtf8(reason));
        _handler->closed(reason);
    }

    bool _tell(bool sent, std::span<const uint8_t> data)
    {
        if (sent) {
            _told.sent(_bytes(data));
        }
        return sent;
    }
    static QByteArray _bytes(std::span<const uint8_t> data)
    {
        return QByteArray(reinterpret_cast<const char *>(data.data()), static_cast<qsizetype>(data.size()));
    }

    const std::unique_ptr<dh::Transport> _transport;
    const Told _told;
    dh::Transport::Handler *_handler = nullptr;
};
