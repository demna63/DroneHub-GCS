#pragma once

#include <doctest.h>

#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <functional>
#include <string>

#include "Fake.h"

/// For the tests with real sockets and ports
namespace fake {

struct Heard final : dh::Transport::Handler
{
    int openings = 0;
    std::vector<std::string> closings;
    std::vector<std::pair<dh::Transport::Peer, Bytes>> data;
    std::function<void()> onData;
    void opened() override { ++openings; }
    void received(std::span<const uint8_t> piece, dh::Transport::Peer from) override
    {
        data.emplace_back(from, Bytes(piece.begin(), piece.end()));
        if (onData) {
            onData();
        }
    }
    void closed(const std::string &reason) override { closings.push_back(reason); }
};

/// Until it is so, at most 5 s
inline bool runs(asio::io_context &loop, const std::function<bool()> &so)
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

/// 50 ms, also when nothing waits in the loop: without the guard run_for() comes back at once then
inline void settles(asio::io_context &loop)
{
    const auto stays = asio::make_work_guard(loop);
    loop.restart();
    loop.run_for(50ms);
}

/// The other end does not read, and more is sent than the system and the queue take: the queue is full of a transfer. Orders
/// of the pilot that are given then are not dropped like more messages of the transfer, and when the other end reads again they
/// are there, each once and as they were given (#306). This is the way from Engine::send through the transport to its queue: Stream itself has tst_stream
inline void checkOrderInFullQueue(asio::io_context &loop, std::unique_ptr<dh::Transport> transport, int floods,
                                  const std::function<void()> &connects, const std::function<Bytes()> &hears)
{
    dh::Engine::Time now{1000s};
    dh::Engine engine([&]() { return now; });
    const int link = engine.addLink(std::move(transport));
    connects();
    REQUIRE(runs(loop, [&]() { return engine.linkOpen(link); }));
    dh::Decoder decoder;
    std::vector<uint16_t> orders;
    int others = 0, heartbeats = 0;
    const auto reads = [&]() {
        decoder.feed(hears(), [&](const mavlink_message_t &message) {
            if (message.msgid == MAVLINK_MSG_ID_COMMAND_LONG) {
                orders.push_back(mavlink_msg_command_long_get_command(&message));
            } else {
                ++(message.msgid == MAVLINK_MSG_ID_HEARTBEAT ? heartbeats : others);
            }
        });
    };
    engine.tick();
    REQUIRE(runs(loop, [&]() { reads(); return heartbeats == 1; }));

    mavlink_message_t text{};
    const char words[MAVLINK_MSG_STATUSTEXT_FIELD_TEXT_LEN] = "0123456789012345678901234567890123456789";
    (void) mavlink_msg_statustext_pack(1, 1, &text, MAV_SEVERITY_INFO, words, 0, 0);
    mavlink_message_t orbit{}, land{};
    mavlink_command_long_t values{};            // to everybody: this engine has heard no vehicle
    values.command = MAV_CMD_DO_ORBIT;
    (void) mavlink_msg_command_long_encode(0, 0, &orbit, &values);
    values.command = MAV_CMD_NAV_LAND;
    (void) mavlink_msg_command_long_encode(0, 0, &land, &values);
    for (int i = 0; i < floods; ++i) {
        if (i % 100 == 0) {
            loop.restart();
            loop.poll();
        }
        (void) engine.send(text);
    }
    loop.restart();
    loop.poll();
    for (int i = 0; i < 200; ++i) {             // the queue is full now, whatever has gone out meanwhile
        (void) engine.send(text);
    }
    CHECK(engine.send(orbit));                  // and then the pilot wants it down: what was ordered last has to arrive last
    (void) engine.send(text);
    CHECK(engine.send(land));
    (void) engine.send(text);
    for (int quiet = 0, before = -1; quiet < 10; quiet = others == before ? quiet + 1 : 0, before = others) {
        reads();                                // at once: an order that waits longer than half a second is dropped, as it has to be
        loop.restart();
        loop.run_for(10ms);
    }
    CHECK(others > 0);
    CHECK(others < floods);
    CHECK(orders == std::vector<uint16_t>{MAV_CMD_DO_ORBIT, MAV_CMD_NAV_LAND});
}

/// The other end does not read, and more is sent than the system and the queue take. When it reads again, one heartbeat
/// from that time is there: without it the vehicle thinks that nobody is flying it. `most`: more than one only where the
/// system itself goes on taking a little (TCP), so that one after the other goes out
inline void checkHeartbeatInFullQueue(asio::io_context &loop, std::unique_ptr<dh::Transport> transport, int floods, int most,
                                      const std::function<void()> &connects, const std::function<Bytes()> &hears)
{
    dh::Engine::Time now{1000s};
    dh::Engine engine([&]() { return now; });
    const int link = engine.addLink(std::move(transport));
    connects();
    REQUIRE(runs(loop, [&]() { return engine.linkOpen(link); }));
    dh::Decoder decoder;
    int heartbeats = 0, others = 0;
    const auto reads = [&]() {
        decoder.feed(hears(), [&](const mavlink_message_t &message) { ++(message.msgid == MAVLINK_MSG_ID_HEARTBEAT ? heartbeats : others); });
    };
    engine.tick();
    REQUIRE(runs(loop, [&]() { reads(); return heartbeats == 1; }));

    mavlink_message_t text{};
    const char words[MAVLINK_MSG_STATUSTEXT_FIELD_TEXT_LEN] = "0123456789012345678901234567890123456789";
    (void) mavlink_msg_statustext_pack(1, 1, &text, MAV_SEVERITY_INFO, words, 0, 0);
    const auto flood = [&](int count) {
        for (int i = 0; i < count; ++i) {
            if (i % 100 == 0) {
                loop.restart();
                loop.poll();
            }
            (void) engine.send(text);
        }
    };
    flood(floods);
    for (int second = 0; second < 3; ++second) {        // into the full queue, and it waits longer than a command may
        now += 1s;
        engine.tick();
        loop.restart();
        loop.run_for(300ms);
        flood(200);
    }
    heartbeats = 0;
    for (int quiet = 0, before = -1; quiet < 10; quiet = others == before ? quiet + 1 : 0, before = others) {
        reads();
        loop.restart();
        loop.run_for(10ms);
    }
    CHECK(others > 0);
    CHECK(others < floods);
    CHECK(heartbeats >= 1);
    CHECK(heartbeats <= most);                          // they do not pile up
    CHECK(decoder.skippedBytes() == 0);
    heartbeats = 0;
    now += 1s;
    engine.tick();
    CHECK(runs(loop, [&]() { reads(); return heartbeats == 1; }));
}

} // namespace fake
