#include "Tcp.h"

#include <asio/connect.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/steady_timer.hpp>
#include <utility>

#include "Stream.h"

namespace dh {

using asio::ip::tcp;

struct Tcp::Session final : Stream<tcp::socket>
{
    Session(asio::io_context &loop, Handler &handler) : Stream(loop, handler), resolver(loop), timer(loop) {}

    std::shared_ptr<Session> self() { return std::static_pointer_cast<Session>(shared_from_this()); }

    void connect(const std::string &host, uint16_t port, std::chrono::milliseconds timeout)
    {
        name = host + ":" + std::to_string(port) + ": ";
        timer.expires_after(timeout);
        timer.async_wait([me = self()](const asio::error_code &error) {
            if (!error) {
                me->fail(me->name + "no answer");
            }
        });
        resolver.async_resolve(host, std::to_string(port), [me = self()](const asio::error_code &error, const tcp::resolver::results_type &addresses) {
            if (me->closed()) {
                return;
            }
            if (error) {
                me->fail(me->name + error.message());
                return;
            }
            asio::async_connect(me->io, addresses, [me](const asio::error_code &failed, const tcp::endpoint &) {
                if (me->closed()) {
                    return;
                }
                if (failed) {
                    me->fail(me->name + failed.message());
                    return;
                }
                (void) me->timer.cancel();
                asio::error_code ignored;
                (void) me->io.set_option(tcp::no_delay(true), ignored);
                me->begin();
            });
        });
    }

    void _onClose() override
    {
        (void) timer.cancel();
        resolver.cancel();
    }

    tcp::resolver resolver;
    asio::steady_timer timer;
    std::string name;
};

Tcp::Tcp(asio::io_context &loop, std::string host, uint16_t port, std::chrono::milliseconds timeout)
    : _loop(loop), _host(std::move(host)), _port(port), _timeout(timeout)
{
}

Tcp::~Tcp()
{
    close();
}

void Tcp::open(Handler &handler)
{
    close();
    _session = std::make_shared<Session>(_loop, handler);
    _session->connect(_host, _port, _timeout);
}

bool Tcp::_send(std::span<const uint8_t> data, Peer to, int kind)
{
    if (to != kOnly || !_session || !_session->opened()) {
        return false;
    }
    using Kind = Session::Kind;
    _session->send(data, kind == 2 ? Kind::Vital : kind == 1 ? Kind::First : Kind::Other);
    return true;
}

void Tcp::close()
{
    if (const auto session = std::exchange(_session, nullptr)) {
        session->close();
    }
}

} // namespace dh
