#include <doctest.h>

#include <asio.hpp>

#include "Fake.h"
#include "Udp.h"

using namespace fake;
using asio::ip::udp;
using Peer = dh::Transport::Peer;

// With real sockets, on this computer only

namespace {

/// What is at the other end
struct Remote
{
    udp::socket socket;
    udp::endpoint to;
    Remote(asio::io_context &loop, uint16_t port) : socket(loop, udp::endpoint(asio::ip::address_v4::loopback(), 0)), to(asio::ip::address_v4::loopback(), port)
    {
        socket.non_blocking(true);
    }
    void says(const Bytes &data) { socket.send_to(asio::buffer(data), to); }
    Bytes hears()
    {
        Bytes all;
        for (;;) {
            uint8_t data[2000];
            asio::error_code error;
            udp::endpoint from;
            const size_t size = socket.receive_from(asio::buffer(data), from, 0, error);
            if (error) {
                return all;
            }
            all.insert(all.end(), data, data + size);
        }
    }
};

struct Heard final : dh::Transport::Handler
{
    int openings = 0;
    std::vector<std::string> closings;
    std::vector<std::pair<Peer, Bytes>> data;
    std::function<void()> onData;
    void opened() override { ++openings; }
    void received(std::span<const uint8_t> piece, Peer from) override
    {
        data.emplace_back(from, Bytes(piece.begin(), piece.end()));
        if (onData) {
            onData();
        }
    }
    void closed(const std::string &reason) override { closings.push_back(reason); }
};

uint16_t freePort(asio::io_context &loop)
{
    return udp::socket(loop, udp::endpoint(udp::v4(), 0)).local_endpoint().port();
}

/// Until it is so, at most 5 s
bool runs(asio::io_context &loop, const std::function<bool()> &so)
{
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (!so()) {
        if (std::chrono::steady_clock::now() > end) {
            return false;
        }
        loop.restart();
        loop.run_for(5ms);
    }
    return true;
}

void settles(asio::io_context &loop)
{
    loop.restart();
    loop.run_for(50ms);
}

} // namespace

TEST_CASE("each address is a peer, and an answer goes only to it")
{
    asio::io_context loop;
    const uint16_t port = freePort(loop);
    Heard heard;
    dh::Udp transport(loop, port);
    transport.open(heard);
    REQUIRE(runs(loop, [&]() { return heard.openings == 1; }));
    Remote one(loop, port), two(loop, port);
    one.says({1, 1});
    REQUIRE(runs(loop, [&]() { return heard.data.size() == 1; }));
    two.says({2});
    REQUIRE(runs(loop, [&]() { return heard.data.size() == 2; }));
    one.says({3});
    REQUIRE(runs(loop, [&]() { return heard.data.size() == 3; }));
    const Peer first = heard.data[0].first, second = heard.data[1].first;
    CHECK(first != dh::Transport::kOnly);
    CHECK(second != dh::Transport::kOnly);
    CHECK(first != second);
    CHECK(heard.data[2].first == first);
    CHECK(heard.data[0].second == Bytes{1, 1});

    CHECK(transport.send(Bytes{7, 8}, second));
    Bytes answer;
    CHECK(runs(loop, [&]() { answer = two.hears(); return !answer.empty(); }));
    CHECK(answer == Bytes{7, 8});
    CHECK(one.hears().empty());
    CHECK_FALSE(transport.send(Bytes{7}, dh::Transport::kOnly));
    CHECK_FALSE(transport.send(Bytes{7}, second + 1));

    transport.forget(second);
    CHECK_FALSE(transport.send(Bytes{7}, second));
    two.says({4});
    REQUIRE(runs(loop, [&]() { return heard.data.size() == 4; }));
    CHECK(heard.data[3].first != first);
    CHECK(heard.data[3].first != second);
}

TEST_CASE("a port that another program has is said, and opens when it is free")
{
    asio::io_context loop;
    auto other = std::make_unique<udp::socket>(loop, udp::endpoint(udp::v4(), 0));
    const uint16_t port = other->local_endpoint().port();
    Heard heard;
    dh::Udp transport(loop, port);
    transport.open(heard);
    REQUIRE(runs(loop, [&]() { return !heard.closings.empty(); }));
    CHECK(heard.openings == 0);
    CHECK_FALSE(heard.closings[0].empty());
    CHECK_FALSE(transport.send(Bytes{1}, 1));
    other.reset();
    transport.open(heard);
    CHECK(runs(loop, [&]() { return heard.openings == 1; }));
    CHECK(heard.closings.size() == 1);
}

TEST_CASE("after close() comes nothing and the port is free; opened again it knows the addresses that were not forgotten")
{
    asio::io_context loop;
    const uint16_t port = freePort(loop);
    Heard heard;
    dh::Udp transport(loop, port);
    transport.open(heard);
    REQUIRE(runs(loop, [&]() { return heard.openings == 1; }));
    Remote remote(loop, port);
    heard.onData = [&]() { transport.close(); };                // from within the call
    remote.says({1});
    REQUIRE(runs(loop, [&]() { return heard.data.size() == 1; }));
    settles(loop);
    remote.says({2});
    settles(loop);
    CHECK(heard.data.size() == 1);
    CHECK(heard.closings.empty());
    CHECK_FALSE(transport.send(Bytes{1}, heard.data[0].first));
    CHECK_NOTHROW(udp::socket(loop, udp::endpoint(udp::v4(), port)));

    heard.onData = {};
    transport.open(heard);
    REQUIRE(runs(loop, [&]() { return heard.openings == 2; }));
    CHECK(transport.send(Bytes{9}, heard.data[0].first));       // before it speaks again
    Bytes answer;
    CHECK(runs(loop, [&]() { answer = remote.hears(); return !answer.empty(); }));
    remote.says({3});
    REQUIRE(runs(loop, [&]() { return heard.data.size() == 2; }));
    CHECK(heard.data[1].first == heard.data[0].first);

    transport.close();
    transport.forget(heard.data[0].first);                      // also while it is closed
    transport.open(heard);
    CHECK_FALSE(transport.send(Bytes{9}, heard.data[0].first));
    remote.says({4});
    REQUIRE(runs(loop, [&]() { return heard.data.size() == 3; }));
    CHECK(heard.data[2].first != heard.data[0].first);
}

TEST_CASE("a transport may go while it is reading")
{
    asio::io_context loop;
    const uint16_t port = freePort(loop);
    Heard heard;
    auto transport = std::make_unique<dh::Udp>(loop, port);
    transport->open(heard);
    REQUIRE(runs(loop, [&]() { return heard.openings == 1; }));
    Remote remote(loop, port);
    remote.says({1});
    transport.reset();
    settles(loop);
    CHECK(heard.data.empty());
    CHECK(heard.closings.empty());
}

TEST_CASE("two vehicles on one port: both hear the heartbeat, and each only its own commands")
{
    asio::io_context loop;
    const uint16_t port = freePort(loop);
    dh::Engine engine;
    engine.addLink(std::make_unique<dh::Udp>(loop, port));
    Remote one(loop, port), two(loop, port);
    Vehicle first{.systemId = 1}, second{.systemId = 2};
    REQUIRE(runs(loop, [&]() { return engine.linkOpen(1); }));
    one.says(first.heartbeat());
    two.says(second.heartbeat());
    REQUIRE(runs(loop, [&]() { return engine.vehicles().size() == 2; }));
    engine.tick();
    CHECK(engine.send(commandTo(2)));
    settles(loop);
    const auto messages = [](Remote &remote) {
        std::vector<uint32_t> ids;
        dh::Decoder().feed(remote.hears(), [&](const mavlink_message_t &message) { ids.push_back(message.msgid); });
        return ids;
    };
    CHECK(messages(one) == std::vector<uint32_t>{MAVLINK_MSG_ID_HEARTBEAT});
    CHECK(messages(two) == std::vector<uint32_t>{MAVLINK_MSG_ID_HEARTBEAT, MAVLINK_MSG_ID_COMMAND_LONG});
}
