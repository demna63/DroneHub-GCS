#pragma once

#include <asio/io_context.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

#include "Transport.h"

namespace dh {

/// Connects to a vehicle, a simulator or a bridge that listens. A connection that does not come in `timeout` has failed
class Tcp final : public Transport
{
public:
    Tcp(asio::io_context &loop, std::string host, uint16_t port, std::chrono::milliseconds timeout = std::chrono::seconds(5));
    ~Tcp() override;

    void open(Handler &handler) override;
    bool send(std::span<const uint8_t> data, Peer to) override { return _send(data, to, 0); }
    bool sendVital(std::span<const uint8_t> data, Peer to) override { return _send(data, to, 2); }
    bool sendFirst(std::span<const uint8_t> data, Peer to) override { return _send(data, to, 1); }
    void close() override;

private:
    bool _send(std::span<const uint8_t> data, Peer to, int kind);       ///< 0 as it comes, 1 an order, 2 vital

    struct Session;

    asio::io_context &_loop;
    const std::string _host;
    const uint16_t _port;
    const std::chrono::milliseconds _timeout;
    std::shared_ptr<Session> _session;      ///< null: closed
};

} // namespace dh
