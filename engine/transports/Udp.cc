#include "Udp.h"

#include <algorithm>
#include <array>
#include <asio/buffer.hpp>
#include <utility>

namespace dh {

using asio::ip::udp;

/// One opening. The loop calls what waits in it even after the socket is closed, so it lives as long as that.
struct Udp::Socket : std::enable_shared_from_this<Udp::Socket>
{
    Socket(Udp &udpTransport, Handler &receiver) : owner(&udpTransport), handler(receiver), socket(udpTransport._loop) {}

    void read()
    {
        socket.async_receive_from(asio::buffer(data), from, [self = shared_from_this()](const asio::error_code &error, size_t size) {
            self->arrived(error, size);
        });
    }

    void arrived(const asio::error_code &error, size_t size)
    {
        if (!owner) {
            return;
        }
        if (!error) {
            auto number = owner->_numbers.find(from);
            if (number == owner->_numbers.end()) {
                number = owner->_numbers.emplace(from, ++owner->_lastPeer).first;
                owner->_addresses.emplace(number->second, from);
            }
            handler.received({data.data(), size}, number->second);
        } else if (error != asio::error::connection_refused && error != asio::error::connection_reset
                   && error != asio::error::message_size) {
            // The three above say something about one address, not about the port
            const std::string reason = error.message();
            owner->close();
            handler.closed(reason);
            return;
        }
        if (owner) {            // the handler may have closed it
            read();
        }
    }

    Udp *owner;                 ///< null: closed
    Handler &handler;
    udp::socket socket;
    udp::endpoint from;
    std::array<uint8_t, 65536> data;
};

Udp::Udp(asio::io_context &loop, uint16_t port, std::vector<Address> targets) : _loop(loop), _port(port), _targets(std::move(targets)) {}

Udp::~Udp()
{
    close();
}

void Udp::open(Handler &handler)
{
    close();
    asio::error_code error;
    for (const Address &target : _targets) {
        const udp::endpoint address(asio::ip::make_address_v4(target.ip, error), target.port);
        if (error) {
            handler.closed("UDP " + std::to_string(_port) + ": \"" + target.ip + "\" is not an IPv4 address");
            return;
        }
        if (target.port == 0) {         // the system would take it, and nothing would ever arrive
            handler.closed("UDP " + std::to_string(_port) + ": " + target.ip + " needs a port, 0 is none");
            return;
        }
        if (std::find(_given.begin(), _given.end(), address) == _given.end()) {
            _given.push_back(address);
        }
    }
    const auto socket = std::make_shared<Socket>(*this, handler);
    (void) socket->socket.open(udp::v4(), error);
    if (!error) {
        // Without reuse_address: two ground stations on one port would take each other's messages
        (void) socket->socket.bind(udp::endpoint(udp::v4(), _port), error);
    }
    if (!error) {
        (void) socket->socket.non_blocking(true, error);
    }
    if (error) {
        handler.closed("UDP " + std::to_string(_port) + ": " + error.message());
        return;
    }
    _socket = socket;
    socket->read();
    handler.opened();
}

bool Udp::send(std::span<const uint8_t> data, Peer to)
{
    if (!_socket) {
        return false;
    }
    asio::error_code dropped;           // no route now, or no room: the next one may get through
    if (to == kOnly) {
        bool any = false;
        for (const udp::endpoint &target : _given) {
            if (!_numbers.contains(target)) {       // else it is a peer, and would get everything twice
                (void) _socket->socket.send_to(asio::buffer(data.data(), data.size()), target, 0, dropped);
                any = true;
            }
        }
        return any;
    }
    const auto address = _addresses.find(to);
    if (address == _addresses.end()) {
        return false;
    }
    (void) _socket->socket.send_to(asio::buffer(data.data(), data.size()), address->second, 0, dropped);
    return true;
}

void Udp::forget(Peer peer)
{
    const auto address = _addresses.find(peer);
    if (address != _addresses.end()) {
        _numbers.erase(address->second);
        _addresses.erase(address);
    }
}

void Udp::close()
{
    if (const auto socket = std::exchange(_socket, nullptr)) {
        socket->owner = nullptr;
        asio::error_code ignored;
        (void) socket->socket.close(ignored);
    }
}

} // namespace dh
