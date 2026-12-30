#pragma once

#include <asio/io_context.hpp>
#include <asio/ip/udp.hpp>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Transport.h"

namespace dh {

/// Listens on a port, on all interfaces. Each address that speaks is a peer of its own. Mostly vehicles speak first. One that
/// waits to be spoken to has to be given in `targets`: until it speaks, it gets what is sent to kOnly, and so the heartbeat
class Udp final : public Transport
{
public:
    struct Address
    {
        std::string ip;                     ///< IPv4, in numbers. A name takes time to look up, and nobody may wait here
        uint16_t port = 0;                  ///< has to be given: with 0 the link does not open
    };

    Udp(asio::io_context &loop, uint16_t port, std::vector<Address> targets = {});
    ~Udp() override;

    void open(Handler &handler) override;
    bool send(std::span<const uint8_t> data, Peer to) override;
    void forget(Peer peer) override;
    void close() override;

private:
    struct Socket;

    asio::io_context &_loop;
    const uint16_t _port;
    const std::vector<Address> _targets;
    std::shared_ptr<Socket> _socket;        ///< null: closed
    std::vector<asio::ip::udp::endpoint> _given;        ///< _targets, once each
    // Over all openings
    Peer _lastPeer = kOnly;
    std::map<asio::ip::udp::endpoint, Peer> _numbers;
    std::map<Peer, asio::ip::udp::endpoint> _addresses;
};

} // namespace dh
