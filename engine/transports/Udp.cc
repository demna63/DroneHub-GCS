#include "Udp.h"

#include <array>
#include <asio/buffer.hpp>
#include <asio/ip/udp.hpp>
#include <map>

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
            auto number = numbers.find(from);
            if (number == numbers.end()) {
                number = numbers.emplace(from, ++owner->_lastPeer).first;
                addresses.emplace(number->second, from);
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
    std::map<udp::endpoint, Peer> numbers;
    std::map<Peer, udp::endpoint> addresses;
};

Udp::Udp(asio::io_context &loop, uint16_t port) : _loop(loop), _port(port) {}

Udp::~Udp()
{
    close();
}

void Udp::open(Handler &handler)
{
    close();
    const auto socket = std::make_shared<Socket>(*this, handler);
    asio::error_code error;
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
    const auto address = _socket->addresses.find(to);
    if (address == _socket->addresses.end()) {
        return false;
    }
    asio::error_code dropped;           // no route now, or no room: the next one may get through
    (void) _socket->socket.send_to(asio::buffer(data.data(), data.size()), address->second, 0, dropped);
    return true;
}

void Udp::forget(Peer peer)
{
    if (!_socket) {
        return;
    }
    const auto address = _socket->addresses.find(peer);
    if (address != _socket->addresses.end()) {
        _socket->numbers.erase(address->second);
        _socket->addresses.erase(address);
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
