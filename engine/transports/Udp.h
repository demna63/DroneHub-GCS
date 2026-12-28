#pragma once

#include <asio/io_context.hpp>
#include <cstdint>
#include <memory>

#include "Transport.h"

namespace dh {

/// Listens on a port, on all interfaces. Vehicles speak first; each address that does is a peer of its own.
class Udp final : public Transport
{
public:
    Udp(asio::io_context &loop, uint16_t port);
    ~Udp() override;

    void open(Handler &handler) override;
    bool send(std::span<const uint8_t> data, Peer to) override;
    void forget(Peer peer) override;
    void close() override;

private:
    struct Socket;

    asio::io_context &_loop;
    const uint16_t _port;
    std::shared_ptr<Socket> _socket;        ///< null: closed
    Peer _lastPeer = kOnly;                 ///< goes on over all openings: a number is never given twice
};

} // namespace dh
