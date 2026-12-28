#pragma once

#include <asio/io_context.hpp>
#include <asio/ip/udp.hpp>
#include <cstdint>
#include <map>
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
    // Over all openings
    Peer _lastPeer = kOnly;
    std::map<asio::ip::udp::endpoint, Peer> _numbers;
    std::map<Peer, asio::ip::udp::endpoint> _addresses;
};

} // namespace dh
