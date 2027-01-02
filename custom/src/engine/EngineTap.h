#pragma once

// Only for the .cc files of this folder, as EngineParts.h

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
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
    bool sendLatest(std::span<const uint8_t> data, Peer to, uint32_t what) override { return _tell(_transport->sendLatest(data, to, what), data); }
    bool sendInTurn(std::span<const uint8_t> data, Peer to, uint32_t what) override { return _tell(_transport->sendInTurn(data, to, what), data); }
    bool sendLast(std::span<const uint8_t> data, Peer to) override { return _tell(_transport->sendLast(data, to), data); }
    void tick() override { _transport->tick(); }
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

// What stands between the engine and its transport has to pass every way of sending on. One that is left out falls back to send()
// of dh::Transport without a word, and the app loses what that way is for: an order would wait behind a transfer again (#306)
static_assert(std::is_same_v<decltype(&EngineTap::sendFirst), bool (EngineTap::*)(std::span<const uint8_t>, dh::Transport::Peer)>,
              "EngineTap has to pass sendFirst on to its transport");
static_assert(std::is_same_v<decltype(&EngineTap::sendVital), bool (EngineTap::*)(std::span<const uint8_t>, dh::Transport::Peer)>,
              "EngineTap has to pass sendVital on to its transport");
static_assert(std::is_same_v<decltype(&EngineTap::sendLatest), bool (EngineTap::*)(std::span<const uint8_t>, dh::Transport::Peer, uint32_t)>,
              "EngineTap has to pass sendLatest on to its transport");
static_assert(std::is_same_v<decltype(&EngineTap::sendLast), bool (EngineTap::*)(std::span<const uint8_t>, dh::Transport::Peer)>,
              "EngineTap has to pass sendLast on to its transport");
static_assert(std::is_same_v<decltype(&EngineTap::tick), void (EngineTap::*)()>, "EngineTap has to pass tick on to its transport");
static_assert(std::is_same_v<decltype(&EngineTap::sendInTurn), bool (EngineTap::*)(std::span<const uint8_t>, dh::Transport::Peer, uint32_t)>,
              "EngineTap has to pass sendInTurn on to its transport");
