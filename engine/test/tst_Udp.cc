#include <doctest.h>

#include <asio.hpp>

#include "Loop.h"
#include "Udp.h"

#include <random>
#include <set>
#include <stdexcept>
#include <vector>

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

/// Nobody holds it until the test opens it, so it is none that the system gives to a socket that asks for any port (Linux from 32768,
/// macOS and Windows from 49152), and none that was given before (#346)
uint16_t freePort(asio::io_context &loop)
{
    constexpr int first = 20000, count = 10000;
    static int next = static_cast<int>(std::random_device()() % count);
    for (int tried = 0; tried < count; ++tried) {
        const auto port = static_cast<uint16_t>(first + next);
        next = (next + 1) % count;
        udp::socket socket(loop, udp::v4());
        asio::error_code taken;
        socket.bind(udp::endpoint(udp::v4(), port), taken);
        if (!taken) {
            return port;
        }
    }
    throw std::runtime_error("no free port");
}

} // namespace

TEST_CASE("settles() waits its time also when nothing waits in the loop")
{
    // Else what was sent to a closed port is still on its way when the test opens the port again
    asio::io_context loop;
    const auto start = std::chrono::steady_clock::now();
    settles(loop);
    CHECK(std::chrono::steady_clock::now() - start >= 50ms);
}

TEST_CASE("a port for later is none that another socket can get meanwhile")
{
    asio::io_context loop;
    std::set<uint16_t> given;
    std::vector<udp::socket> others;
    for (int i = 0; i < 200; ++i) {
        given.insert(freePort(loop));
        others.emplace_back(loop, udp::endpoint(udp::v4(), 0));      // any port, as every program asks
    }
    CHECK(given.size() == 200);
    for (const udp::socket &other : others) {
        CHECK(given.count(other.local_endpoint().port()) == 0);
    }
    CHECK(*given.rbegin() < 32768);
}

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

// The vehicle may wait until somebody speaks to it: then its address has to be given (E1)

TEST_CASE("an address that was given is written to first, and once it speaks it is one peer and not two")
{
    asio::io_context loop;
    const uint16_t port = freePort(loop);
    Remote vehicle(loop, port), other(loop, port);
    const uint16_t itsPort = vehicle.socket.local_endpoint().port();
    dh::Engine engine;
    // The same one twice counts once
    engine.addLink(std::make_unique<dh::Udp>(loop, port, std::vector<dh::Udp::Address>{{"127.0.0.1", itsPort}, {"127.0.0.1", itsPort}}));
    REQUIRE(runs(loop, [&]() { return engine.linkOpen(1); }));
    engine.tick();
    settles(loop);
    int heartbeats = 0, commands = 0;
    const auto hears = [&]() {
        heartbeats = commands = 0;
        dh::Decoder().feed(vehicle.hears(), [&](const mavlink_message_t &message) {
            ++(message.msgid == MAVLINK_MSG_ID_HEARTBEAT ? heartbeats : commands);
        });
    };
    hears();
    CHECK(heartbeats == 1);
    CHECK(engine.send(commandTo(1)).why == dh::Engine::Sent::Why::NoVehicle);
    settles(loop);
    hears();
    CHECK(commands == 0);                                       // nobody knows yet that it is there

    Vehicle speaks;
    vehicle.says(speaks.heartbeat());
    REQUIRE(runs(loop, [&]() { return engine.vehicles().size() == 1; }));
    CHECK(engine.send(commandTo(1)));
    mavlink_message_t all{};
    mavlink_gps_rtcm_data_t values{};
    (void) mavlink_msg_gps_rtcm_data_encode(0, 0, &all, &values);
    CHECK(engine.send(all));
    settles(loop);
    hears();
    CHECK(commands == 2);                                       // each of them once
    CHECK_FALSE(engine.vehicle(1)->twoAddresses);
    CHECK(other.hears().empty());
}

TEST_CASE("an address that was given is written to again when it is forgotten, and after the port was closed")
{
    asio::io_context loop;
    const uint16_t port = freePort(loop);
    Remote vehicle(loop, port);
    Heard heard;
    dh::Udp transport(loop, port, {{"127.0.0.1", vehicle.socket.local_endpoint().port()}});
    CHECK_FALSE(transport.send(Bytes{1}, dh::Transport::kOnly));            // not open yet
    transport.open(heard);
    REQUIRE(runs(loop, [&]() { return heard.openings == 1; }));
    const auto comes = [&]() {
        (void) vehicle.hears();
        const bool sent = transport.send(Bytes{5}, dh::Transport::kOnly);
        settles(loop);
        CHECK(sent == (vehicle.hears() == Bytes{5}));
        return sent;
    };
    CHECK(comes());
    vehicle.says({1});
    REQUIRE(runs(loop, [&]() { return heard.data.size() == 1; }));
    CHECK_FALSE(comes());
    transport.forget(heard.data[0].first);
    CHECK(comes());
    transport.close();
    CHECK_FALSE(comes());
    transport.open(heard);
    REQUIRE(runs(loop, [&]() { return heard.openings == 2; }));
    CHECK(comes());
}

TEST_CASE("an address that is none is said, and the port is not opened")
{
    asio::io_context loop;
    for (const char *const wrong : {"", "drone.local", "::1", "10.0.0.300"}) {
        CAPTURE(wrong);
        Heard heard;
        dh::Udp transport(loop, freePort(loop), {{"127.0.0.1", 1}, {wrong, 14550}});
        transport.open(heard);
        REQUIRE(heard.closings.size() == 1);
        CHECK(heard.closings[0].find("address") != std::string::npos);
        CHECK(heard.openings == 0);
    }
}

TEST_CASE("an address with port 0 is said, and the port is not opened: nothing would ever arrive there")
{
    asio::io_context loop;
    const uint16_t port = freePort(loop);
    Heard heard;
    dh::Udp transport(loop, port, {{"127.0.0.1", 14550}, {"127.0.0.2", 0}});
    transport.open(heard);
    REQUIRE(heard.closings.size() == 1);
    CHECK(heard.closings[0].find("127.0.0.2") != std::string::npos);
    CHECK(heard.closings[0].find("port") != std::string::npos);
    CHECK(heard.openings == 0);
    CHECK_FALSE(transport.send(std::array<uint8_t, 1>{1}, dh::Transport::kOnly));
}
