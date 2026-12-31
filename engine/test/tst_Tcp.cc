#include <doctest.h>

#include <asio.hpp>

#include "Loop.h"
#include "Tcp.h"

using namespace fake;
using asio::ip::tcp;

// With real sockets, on this computer only

namespace {

/// What is at the other end
struct Server
{
    tcp::acceptor acceptor;
    tcp::socket socket;
    explicit Server(asio::io_context &loop, uint16_t port = 0)
        : acceptor(loop, tcp::endpoint(asio::ip::address_v4::loopback(), port)), socket(loop)
    {
        // Else the system lets some MB wait for a side that does not read, on macOS in 39000 pieces for one test. That memory
        // is shared by all programs: with a dozen of these at once nothing got through any more, and the Mac restarted (#168)
        acceptor.set_option(tcp::acceptor::receive_buffer_size(16 * 1024));
        acceptor.non_blocking(true);
    }
    uint16_t port() const { return acceptor.local_endpoint().port(); }
    bool accepts()
    {
        asio::error_code error;
        (void) acceptor.accept(socket, error);
        if (!error) {
            socket.non_blocking(true);
        }
        return !error;
    }
    void says(const Bytes &data) { asio::write(socket, asio::buffer(data)); }
    Bytes hears()
    {
        Bytes all;
        for (;;) {
            uint8_t data[4096];
            asio::error_code error;
            const size_t size = socket.read_some(asio::buffer(data), error);
            if (error) {
                return all;
            }
            all.insert(all.end(), data, data + size);
        }
    }
};

Bytes joined(const Heard &heard)
{
    Bytes all;
    for (const auto &[peer, piece] : heard.data) {
        CHECK(peer == dh::Transport::kOnly);
        all.insert(all.end(), piece.begin(), piece.end());
    }
    return all;
}

} // namespace

TEST_CASE("TCP: bytes go both ways, in order")
{
    asio::io_context loop;
    Server server(loop);
    Heard heard;
    dh::Tcp transport(loop, "127.0.0.1", server.port());
    CHECK_FALSE(transport.send(Bytes{1}, dh::Transport::kOnly));
    transport.open(heard);
    REQUIRE(runs(loop, [&]() { return server.accepts(); }));
    REQUIRE(runs(loop, [&]() { return heard.openings == 1; }));
    server.says({1, 2});
    server.says({3});
    REQUIRE(runs(loop, [&]() { return joined(heard).size() == 3; }));
    CHECK(joined(heard) == Bytes{1, 2, 3});
    CHECK(transport.send(Bytes{4, 5}, dh::Transport::kOnly));
    CHECK(transport.send(Bytes{6}, dh::Transport::kOnly));      // at once: a command right after the heartbeat
    CHECK(transport.send(Bytes{7}, dh::Transport::kOnly));
    Bytes answer;
    CHECK(runs(loop, [&]() {
        const Bytes piece = server.hears();
        answer.insert(answer.end(), piece.begin(), piece.end());
        return answer.size() == 4;
    }));
    CHECK(answer == Bytes{4, 5, 6, 7});
}

TEST_CASE("TCP: nobody listens, a wrong name, no answer: it is said, and only once")
{
    asio::io_context loop;
    uint16_t port = 0;
    {
        port = Server(loop).port();
    }
    Heard heard;
    SUBCASE("nobody listens") {
        dh::Tcp transport(loop, "127.0.0.1", port);
        transport.open(heard);
        REQUIRE(runs(loop, [&]() { return !heard.closings.empty(); }));
        settles(loop);
    }
    SUBCASE("a wrong name") {
        dh::Tcp transport(loop, "no-such-host.invalid", port);
        transport.open(heard);
        REQUIRE(runs(loop, [&]() { return !heard.closings.empty(); }));
        settles(loop);
    }
    SUBCASE("no answer") {
        dh::Tcp transport(loop, "192.0.2.1", port, 200ms);      // for documentation: nobody has it
        transport.open(heard);
        REQUIRE(runs(loop, [&]() { return !heard.closings.empty(); }));
        settles(loop);
    }
    CHECK(heard.openings == 0);
    REQUIRE(heard.closings.size() == 1);
    CHECK_FALSE(heard.closings[0].empty());
}

TEST_CASE("TCP: the other side closes; opened again it works")
{
    asio::io_context loop;
    Server server(loop);
    Heard heard;
    dh::Tcp transport(loop, "127.0.0.1", server.port());
    for (int round = 1; round <= 2; ++round) {
        CAPTURE(round);
        transport.open(heard);
        REQUIRE(runs(loop, [&]() { return server.accepts(); }));
        REQUIRE(runs(loop, [&]() { return heard.openings == round; }));
        server.says({uint8_t(round)});
        REQUIRE(runs(loop, [&]() { return int(heard.data.size()) == round; }));
        server.socket.close();
        REQUIRE(runs(loop, [&]() { return int(heard.closings.size()) == round; }));
        CHECK_FALSE(transport.send(Bytes{1}, dh::Transport::kOnly));
        settles(loop);
        CHECK(int(heard.closings.size()) == round);
    }
}

TEST_CASE("TCP: after close() comes nothing, at any moment")
{
    asio::io_context loop;
    Server server(loop);
    Heard heard;
    auto transport = std::make_unique<dh::Tcp>(loop, "127.0.0.1", server.port());
    SUBCASE("while it connects") {
        transport->open(heard);
        SUBCASE("closed") { transport->close(); }
        SUBCASE("gone") { transport.reset(); }
        settles(loop);
        CHECK(heard.openings == 0);
    }
    SUBCASE("from within a call") {
        transport->open(heard);
        REQUIRE(runs(loop, [&]() { return server.accepts() && heard.openings <= 1; }));
        REQUIRE(runs(loop, [&]() { return heard.openings == 1; }));
        SUBCASE("closed") { heard.onData = [&]() { transport->close(); }; }
        SUBCASE("gone") { heard.onData = [&]() { transport.reset(); }; }
        server.says({1});
        REQUIRE(runs(loop, [&]() { return heard.data.size() == 1; }));
        asio::error_code gone;
        (void) asio::write(server.socket, asio::buffer(Bytes{2}), gone);
        settles(loop);
        CHECK(heard.data.size() == 1);
    }
    CHECK(heard.closings.empty());
}

TEST_CASE("TCP: the other side does not read: nothing waits, only whole messages are dropped, and no old one comes later")
{
    asio::io_context loop;
    Server server(loop);
    Heard heard;
    dh::Tcp transport(loop, "127.0.0.1", server.port());
    transport.open(heard);
    REQUIRE(runs(loop, [&]() { return server.accepts(); }));
    REQUIRE(runs(loop, [&]() { return heard.openings == 1; }));
    Vehicle sender;
    constexpr int kMany = 200000;               // some MB, more than the system takes
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kMany; ++i) {
        CHECK_MESSAGE(transport.send(sender.text("0123456789012345678901234567890123456789"), dh::Transport::kOnly), i);
        if (i % 100 == 0) {
            loop.restart();
            loop.poll();
        }
    }
    CHECK(std::chrono::steady_clock::now() - start < 20s);
    loop.restart();
    loop.run_for(700ms);                        // what waits is too old now
    dh::Decoder decoder;
    int messages = 0;
    bool fresh = false;
    const auto reads = [&]() {
        decoder.feed(server.hears(), [&](const mavlink_message_t &message) {
            ++messages;
            fresh = fresh || message.msgid == MAVLINK_MSG_ID_HEARTBEAT;
        });
        return fresh;
    };
    for (int quiet = 0, before = -1; quiet < 5; quiet = messages == before ? quiet + 1 : 0, before = messages) {
        (void) reads();
        loop.restart();
        loop.run_for(10ms);
    }
    CHECK(messages > 100);
    CHECK(messages < kMany);
    CHECK(transport.send(sender.heartbeat(), dh::Transport::kOnly));
    CHECK(runs(loop, reads));                   // it goes on
    CHECK(decoder.skippedBytes() == 0);         // no half message in between
}

TEST_CASE("TCP: the heartbeat is not dropped when the queue is full")
{
    asio::io_context loop;
    Server server(loop);
    checkHeartbeatInFullQueue(loop, std::make_unique<dh::Tcp>(loop, "127.0.0.1", server.port()), 200000, 3,
                              [&]() { REQUIRE(runs(loop, [&]() { return server.accepts(); })); }, [&]() { return server.hears(); });
}

TEST_CASE("TCP: an order of the pilot is not dropped when the queue is full of a transfer (#306)")
{
    asio::io_context loop;
    Server server(loop);
    checkOrderInFullQueue(loop, std::make_unique<dh::Tcp>(loop, "127.0.0.1", server.port()), 200000,
                          [&]() { REQUIRE(runs(loop, [&]() { return server.accepts(); })); }, [&]() { return server.hears(); });
}

TEST_CASE("TCP: the engine connects by itself when the vehicle comes, and again when it has gone")
{
    asio::io_context loop;
    uint16_t port = 0;
    {
        port = Server(loop).port();
    }
    dh::Engine::Config config;
    config.reopenAfter = 50ms;
    dh::Engine engine(config);
    const int id = engine.addLink(std::make_unique<dh::Tcp>(loop, "127.0.0.1", port));
    const auto ticks = [&](const std::function<bool()> &so) {
        return runs(loop, [&]() { engine.tick(); return so(); });
    };
    settles(loop);
    CHECK_FALSE(engine.linkOpen(id));
    Vehicle vehicle;
    Server server(loop, port);
    for (int round = 0; round < 2; ++round) {
        REQUIRE(ticks([&]() { return server.accepts(); }));
        server.says(vehicle.heartbeat());
        REQUIRE(ticks([&]() { return engine.vehicle(1) && !engine.vehicle(1)->lost; }));
        server.socket.close();
        REQUIRE(ticks([&]() { return engine.vehicle(1)->lost; }));
    }
}
