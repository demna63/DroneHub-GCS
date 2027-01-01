#include <doctest.h>

#include <random>

#include "Fake.h"
#include "Identity.h"

using namespace fake;
using Kind = dh::Engine::Event::Kind;
using Why = dh::Engine::Sent::Why;

// One id on two links, as with two radios: one vehicle, or two of them (#199)

namespace {

/// An autopilot that says who it is when it is asked
struct Craft
{
    uint8_t number = 1;                         ///< of its hardware; 0: it has none
    std::chrono::milliseconds clock = 100s;     ///< since its start, when the test begins
    bool saysNumber = true;
    bool saysTime = true;
};

/// A link and the vehicle at its other end
struct Way
{
    struct OnTheWay { dh::Engine::Time due; Bytes data; };

    std::shared_ptr<Wire> wire;
    int id = 0;
    Craft *craft = nullptr;
    bool up = true, down = true;                ///< to the vehicle, and from it
    std::chrono::milliseconds there = 0ms, back = 0ms;
    double loss = 0;
    Vehicle speaks{};                           ///< the autopilot numbers its messages for each link
    std::deque<OnTheWay> toCraft{}, toEngine{};
    int commands = 0;                           ///< that it got, but for what the engine asks to know who it is
    int numberAsked = 0, timeAsked = 0;
};

struct WaysWorld : World
{
    using World::World;
    std::deque<Craft> crafts;
    std::deque<Way> ways;
    std::mt19937 random{1};
    dh::Engine::Time began = now;

    Craft &craft(Craft values = {}) { return crafts.emplace_back(values); }
    Way &way(Craft &craft)
    {
        const auto [wire, id] = link();
        return ways.emplace_back(Way{.wire = wire, .id = id, .craft = &craft});
    }
    bool lost(double share) { return std::uniform_real_distribution<>(0, 1)(random) < share; }

    void answer(Way &way, const mavlink_message_t &message)
    {
        const Craft &craft = *way.craft;
        mavlink_message_t out{};
        if (message.msgid == MAVLINK_MSG_ID_TIMESYNC && mavlink_msg_timesync_get_tc1(&message) == 0) {
            ++way.timeAsked;
            if (craft.saysTime) {
                mavlink_timesync_t values{};
                values.tc1 = std::chrono::nanoseconds(now - began + craft.clock).count();
                values.ts1 = mavlink_msg_timesync_get_ts1(&message);
                (void) mavlink_msg_timesync_encode_status(1, 1, &way.speaks.status, &out, &values);
                way.toEngine.push_back({now + way.back, Vehicle::bytes(out)});
            }
        } else if (message.msgid == MAVLINK_MSG_ID_COMMAND_LONG && mavlink_msg_command_long_get_param1(&message) == float(MAVLINK_MSG_ID_AUTOPILOT_VERSION)
                   && mavlink_msg_command_long_get_command(&message) == MAV_CMD_REQUEST_MESSAGE) {
            ++way.numberAsked;
            if (craft.saysNumber) {
                mavlink_autopilot_version_t values{};
                values.uid2[3] = craft.number;
                (void) mavlink_msg_autopilot_version_encode_status(1, 1, &way.speaks.status, &out, &values);
                way.toEngine.push_back({now + way.back, Vehicle::bytes(out)});
            }
        } else if (message.msgid != MAVLINK_MSG_ID_HEARTBEAT) {
            ++way.commands;
        }
    }

    /// Everybody speaks, each way as slow and as bad as it is
    void run(std::chrono::milliseconds time)
    {
        constexpr auto step = 20ms;
        for (auto passed = 0ms; passed < time; passed += step) {
            now += step;
            const bool second = std::chrono::duration_cast<std::chrono::milliseconds>(now - began) % 1000ms == 0ms;
            for (Way &way : ways) {
                if (second) {
                    way.toEngine.push_back({now + way.back, way.speaks.heartbeat()});
                }
                dh::Decoder().feed(std::exchange(way.wire->sent[dh::Transport::kOnly], {}), [&](const mavlink_message_t &message) {
                    if (way.up && !lost(way.loss)) {
                        way.toCraft.push_back({now + way.there, Vehicle::bytes(message)});
                    }
                });
                while (!way.toCraft.empty() && way.toCraft.front().due <= now) {
                    dh::Decoder().feed(way.toCraft.front().data, [&](const mavlink_message_t &message) { answer(way, message); });
                    way.toCraft.pop_front();
                }
                while (!way.toEngine.empty() && way.toEngine.front().due <= now) {
                    if (way.down && way.wire->handler && !lost(way.loss)) {
                        way.wire->handler->received(way.toEngine.front().data);
                    }
                    way.toEngine.pop_front();
                }
            }
            engine.tick();
        }
    }

    /// Whether a command goes out now, and that it goes nowhere if not
    Why command()
    {
        mavlink_message_t message{};
        mavlink_command_long_t values{};
        values.target_system = 1;
        values.target_component = 1;
        values.command = MAV_CMD_COMPONENT_ARM_DISARM;
        values.param1 = 1;
        (void) mavlink_msg_command_long_encode(0, 0, &message, &values);
        return engine.send(message).why;
    }
    /// The order to stop the motors at once
    Why stop()
    {
        mavlink_message_t message{};
        mavlink_command_long_t values{};
        values.target_system = 1;
        values.target_component = 1;
        values.command = MAV_CMD_COMPONENT_ARM_DISARM;
        values.param2 = 21196;
        (void) mavlink_msg_command_long_encode(0, 0, &message, &values);
        return engine.send(message).why;
    }
    int commands() const
    {
        int all = 0;
        for (const Way &way : ways) {
            all += way.commands;
        }
        return all;
    }
};

} // namespace

TEST_CASE("ways: two vehicles with one id on two links are noticed, and nothing is sent to them, also when one is gone")
{
    WaysWorld world;
    Craft &one = world.craft({.number = 1, .clock = 100s});
    Craft other{.number = 2, .clock = 100s};
    SUBCASE("another number") {}
    SUBCASE("the same number, another clock") { other = {.number = 1, .clock = 100200ms}; }
    SUBCASE("no number, another clock") { one.number = 0; other = {.number = 0, .clock = 100200ms}; }
    SUBCASE("another number, and they do not say the time") { one.saysTime = other.saysTime = false; }
    Way &a = world.way(one);
    Way &b = world.way(world.craft(other));
    world.run(3s);
    REQUIRE(world.count(Kind::SameIdOnLink) == 1);
    CHECK(world.engine.vehicle(1)->sameId);
    CHECK(world.engine.vehicle(1)->twoAddresses);
    CHECK(world.command() == Why::SameId);

    world.run(20s);
    CHECK(world.command() == Why::SameId);
    a.up = a.down = false;                              // the one that was used is gone, or only its radio
    for (int i = 0; i < 60; ++i) {
        world.run(1s);
        CHECK(world.command() == Why::SameId);
    }
    CHECK(world.engine.vehicle(1)->lost);
    CHECK(world.engine.vehicle(1)->link == a.id);
    CHECK(world.count(Kind::VehicleLost) == 1);
    CHECK(world.count(Kind::LinkChanged) == 0);
    a.up = a.down = true;
    world.run(20s);
    CHECK(world.command() == Why::SameId);
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    CHECK(world.count(Kind::SameIdEnded) == 0);
    CHECK(world.commands() == 0);
    CHECK(b.commands == 0);
}

TEST_CASE("ways: two vehicles with one id: noticed also on slow and bad ways")
{
    WaysWorld world;
    Way &a = world.way(world.craft({.number = 1}));
    Way &b = world.way(world.craft({.number = 2}));
    a.there = a.back = 300ms;
    b.there = b.back = 400ms;
    a.loss = b.loss = 0.3;
    world.run(40s);
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    CHECK(world.command() == Why::SameId);
}

TEST_CASE("ways: the first vehicle is gone before the second one has said its number")
{
    WaysWorld world;
    Way &a = world.way(world.craft({.number = 1}));
    Craft &two = world.craft({.number = 2, .saysNumber = false, .saysTime = false});
    Way &b = world.way(two);
    world.run(5s);
    CHECK(world.command() == Why::Sent);                // nobody knows yet: as if it were one
    a.up = a.down = false;
    world.run(6s);
    CHECK(world.engine.vehicle(1)->link == b.id);
    two.saysNumber = true;
    world.run(11s);
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    CHECK(world.command() == Why::SameId);
}

TEST_CASE("ways: the link of the first vehicle is closed before the second one has said its number")
{
    for (int after = 0; after < 10; ++after) {          // seconds until it says it
        CAPTURE(after);
        WaysWorld world;
        Way &a = world.way(world.craft({.number = 1}));
        Craft &two = world.craft({.number = 2, .saysNumber = false, .saysTime = false});
        Way &b = world.way(two);
        world.run(5s);
        a.wire->opens = false;                          // the cable is out, and stays out
        a.wire->breaks();
        CHECK(world.engine.vehicle(1)->link == b.id);
        world.run(std::chrono::seconds(after));
        two.saysNumber = true;
        world.run(11s);
        CHECK(world.count(Kind::SameIdOnLink) == 1);
        const int before = b.commands;
        CHECK(world.command() == Why::SameId);
        world.run(1s);
        CHECK(b.commands == before);
    }
}

TEST_CASE("ways: what was known of a link that was closed does not count for who is there when it is open again")
{
    WaysWorld world;
    Way &a = world.way(world.craft({.number = 1}));
    Craft &two = world.craft({.number = 2, .saysNumber = false, .saysTime = false});
    Way &b = world.way(two);
    world.run(5s);
    a.wire->breaks();                                   // the engine opens it again after a second
    a.craft = &two;                                     // and it leads to the other vehicle now
    world.run(3s);
    two.saysNumber = two.saysTime = true;
    world.run(20s);
    CHECK(world.count(Kind::SameIdOnLink) == 0);
    CHECK(world.command() == Why::Sent);
    world.run(1s);
    CHECK(a.commands + b.commands == 1);
}

TEST_CASE("ways: three links, one to another vehicle: over when that one is removed, whatever the third one does")
{
    enum Third { There, Silent, Closed };
    // The last one is what two real vehicles are like
    for (const Craft &other : {Craft{.number = 2}, Craft{.number = 1, .clock = 100200ms}, Craft{.number = 2, .clock = 100200ms}}) {
        for (const Third third : {There, Silent, Closed}) {
            CAPTURE(int(other.number));
            CAPTURE(other.clock.count());
            CAPTURE(int(third));
            WaysWorld world;
            Craft &one = world.craft({.number = 1});
            Way &a = world.way(one);
            Way &b = world.way(world.craft(other));
            Way &c = world.way(one);
            world.run(5s);
            REQUIRE(world.count(Kind::SameIdOnLink) == 1);
            c.up = c.down = third != Silent;
            if (third == Closed) {
                c.wire->opens = false;
                c.wire->breaks();
            }
            world.run(10s);
            CHECK(world.command() == Why::SameId);
            world.engine.removeLink(b.id);
            world.run(12s);
            CHECK(world.count(Kind::SameIdEnded) == 1);
            CHECK(world.engine.vehicle(1)->link == a.id);
            CHECK(world.command() == Why::Sent);
            world.run(1s);
            CHECK(a.commands == 1);
        }
    }
}

TEST_CASE("ways: three links, one to another vehicle: not over while nobody knows who is on the third one")
{
    WaysWorld world;
    (void) world.way(world.craft({.number = 1}));
    Way &b = world.way(world.craft({.number = 2}));
    Craft &third = world.craft({.number = 1, .saysNumber = false, .saysTime = false});
    (void) world.way(third);
    world.run(5s);
    REQUIRE(world.count(Kind::SameIdOnLink) == 1);
    world.engine.removeLink(b.id);
    world.run(12s);
    CHECK(world.command() == Why::SameId);
    third.saysNumber = true;
    world.run(12s);
    CHECK(world.count(Kind::SameIdEnded) == 1);
    CHECK(world.command() == Why::Sent);
}

TEST_CASE("ways: three links, two of them to other vehicles: not over when only one of these is removed")
{
    WaysWorld world;
    Way &a = world.way(world.craft({.number = 1}));
    Way &b = world.way(world.craft({.number = 2}));
    Way &c = world.way(world.craft({.number = 3}));
    world.run(5s);
    REQUIRE(world.count(Kind::SameIdOnLink) == 1);
    SUBCASE("all are there") {}
    SUBCASE("the third one is silent") { c.up = c.down = false; }
    SUBCASE("the third one is closed")
    {
        c.wire->opens = false;
        c.wire->breaks();
    }
    world.run(10s);
    world.engine.removeLink(b.id);
    world.run(12s);
    CHECK(world.count(Kind::SameIdEnded) == 0);
    CHECK(world.command() == Why::SameId);
    CHECK(a.commands == 0);
}

TEST_CASE("ways: two vehicles with one id: over when the link of one of them is removed")
{
    WaysWorld world;
    Way &a = world.way(world.craft({.number = 1}));
    Way &b = world.way(world.craft({.number = 2}));
    world.run(5s);
    REQUIRE(world.count(Kind::SameIdOnLink) == 1);
    SUBCASE("the one that was used")
    {
        world.engine.removeLink(a.id);
        world.run(2s);
        CHECK(world.engine.vehicle(1)->link == b.id);
        CHECK(world.command() == Why::Sent);
        world.run(1s);
        CHECK(b.commands == 1);
    }
    SUBCASE("the other one")
    {
        world.engine.removeLink(b.id);
        CHECK(world.engine.vehicle(1)->link == a.id);
        CHECK(world.command() == Why::Sent);
        world.run(1s);
        CHECK(a.commands == 1);
    }
    CHECK(world.count(Kind::SameIdEnded) == 1);
    CHECK_FALSE(world.engine.vehicle(1)->sameId);
}

TEST_CASE("ways: a link may be removed by who is told that there are two, and nothing of what has shown it goes to a certain listener")
{
    WaysWorld world;
    (void) world.way(world.craft({.number = 1}));
    Way &b = world.way(world.craft({.number = 2}));
    int sure = 0;
    (void) world.engine.listen({.messageId = MAVLINK_MSG_ID_AUTOPILOT_VERSION, .certain = true}, [&](const mavlink_message_t &, int link) { sure += link == b.id; });
    bool removes = false;
    SUBCASE("removed") { removes = true; }
    SUBCASE("not removed") {}
    world.engine.onEvent([&](const dh::Engine::Event &event) {
        world.events.push_back(event);
        if (event.kind == Kind::SameIdOnLink && removes) {
            world.engine.removeLink(event.link);
        }
    });
    world.run(5s);
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    CHECK(world.count(Kind::SameIdEnded) == (removes ? 1 : 0));
    CHECK(sure == 0);
    CHECK(world.command() == (removes ? Why::Sent : Why::SameId));
}

TEST_CASE("ways: two vehicles with one id: over when both ways lead to the same one")
{
    WaysWorld world;
    Craft &one = world.craft({.number = 1});
    Craft two{.number = 2};
    SUBCASE("another number") {}
    SUBCASE("another clock") { two = {.number = 1, .clock = 100200ms}; }
    Way &a = world.way(one);
    Way &b = world.way(world.craft(two));
    world.run(5s);
    REQUIRE(world.count(Kind::SameIdOnLink) == 1);
    b.craft = &one;                                     // the radio is put on the other vehicle
    world.run(15s);
    CHECK(world.count(Kind::SameIdEnded) == 1);
    CHECK(world.command() == Why::Sent);
    world.run(1s);
    CHECK(a.commands == 1);
    CHECK(b.commands == 0);
}

TEST_CASE("ways: slow answers that would hide the difference of the clocks do not end it")
{
    WaysWorld world;
    Way &a = world.way(world.craft({.clock = 100s}));
    Way &b = world.way(world.craft({.clock = 100200ms}));
    world.run(5s);
    REQUIRE(world.count(Kind::SameIdOnLink) == 1);
    a.there = a.back = 400ms;
    b.there = b.back = 400ms;
    world.run(60s);
    CHECK(world.count(Kind::SameIdEnded) == 0);
    CHECK(world.command() == Why::SameId);
}

TEST_CASE("ways: one vehicle on two links goes on as before, on equal, slow and bad ways")
{
    WaysWorld world;
    Craft &craft = world.craft();
    Way &a = world.way(craft);
    Way &b = world.way(craft);
    SUBCASE("equal") {}
    SUBCASE("slow, one of them more") { a.there = a.back = 30ms; b.there = b.back = 400ms; }
    SUBCASE("slow in one direction, the other way round on the other") { a.there = b.back = 400ms; a.back = b.there = 20ms; }
    SUBCASE("bad") { a.loss = b.loss = 0.3; b.there = b.back = 300ms; }
    SUBCASE("it has no number") { craft.number = 0; }
    SUBCASE("it does not say its number") { craft.saysNumber = false; }
    SUBCASE("it does not say the time") { craft.saysTime = false; }
    SUBCASE("it says nothing") { craft.saysNumber = craft.saysTime = false; }
    world.run(4s);                                      // until it is found, also on a bad way
    for (int i = 0; i < 60; ++i) {
        world.run(1s);
        CHECK(world.command() == Why::Sent);
    }
    CHECK(world.count(Kind::SameIdOnLink) == 0);
    CHECK_FALSE(world.engine.vehicle(1)->sameId);
    a.loss = b.loss = 0;
    const bool onA = world.engine.vehicle(1)->link == a.id;
    Way &used = onA ? a : b, &spare = onA ? b : a;
    const int before = spare.commands;
    used.up = used.down = false;
    world.run(5s);
    CHECK(world.engine.vehicle(1)->link == spare.id);
    CHECK(world.command() == Why::Sent);
    world.run(1s);
    CHECK(spare.commands == before + 1);
    CHECK(world.count(Kind::SameIdOnLink) == 0);
}

TEST_CASE("ways: a vehicle that starts again is not taken for two, though its clock does")
{
    for (int late = 0; late < 1000; late += 100) {      // whenever that is between two questions
        CAPTURE(late);
        WaysWorld world;
        Craft &craft = world.craft({.clock = 500s});
        Way &a = world.way(craft);
        Way &b = world.way(craft);
        a.there = a.back = 20ms;
        b.there = b.back = 160ms;
        world.run(10s + std::chrono::milliseconds(late));
        a.up = a.down = b.up = b.down = false;
        world.run(2s);
        craft.clock = 10ms - std::chrono::duration_cast<std::chrono::milliseconds>(world.now - world.began);
        a.up = a.down = b.up = b.down = true;
        world.run(20s);
        CHECK(world.count(Kind::SameIdOnLink) == 0);
        CHECK(world.command() == Why::Sent);
    }
}

TEST_CASE("ways: a vehicle with one way is asked nothing, one with two only who it is")
{
    WaysWorld world;
    Craft &craft = world.craft();
    Way &a = world.way(craft);
    world.run(20s);
    CHECK(a.timeAsked + a.numberAsked == 0);
    Way &b = world.way(craft);
    int heard = 0;
    (void) world.engine.listen({.messageId = MAVLINK_MSG_ID_TIMESYNC}, [&](const mavlink_message_t &, int) { ++heard; });
    world.run(60s);
    for (const Way *way : {&a, &b}) {
        CHECK(way->timeAsked >= 58);
        CHECK(way->timeAsked <= 61);
        CHECK(way->numberAsked == 1);                   // it has answered
        CHECK(way->commands == 0);
    }
    CHECK(heard == 0);                                  // the answers are nobody else's
}

TEST_CASE("ways: a vehicle that does not say its number is not asked all the time")
{
    WaysWorld world;
    Craft &craft = world.craft({.saysNumber = false});
    Way &a = world.way(craft);
    (void) world.way(craft);
    world.run(60s);
    CHECK(a.numberAsked >= 6);
    CHECK(a.numberAsked <= 10);
}

TEST_CASE("ways: a silence of 3 s does not make the engine forget the number: the vehicle may not be able to say it again")
{
    for (auto phase = 0ms; phase < 1000ms; phase += 100ms) {        // of the silence, to the heartbeats
        CAPTURE(phase.count());
        WaysWorld world;
        Way &a = world.way(world.craft({.number = 1}));
        Craft &two = world.craft({.number = 2, .saysNumber = false, .saysTime = false});
        Way &b = world.way(two);
        world.run(5s + phase);
        a.up = a.down = b.up = b.down = false;
        world.run(3s);                                  // the heartbeat is lost, 3.5 s, but the way is not taken for a silent one
        a.down = b.up = b.down = true;                  // the first one does not hear us any more
        two.saysNumber = true;
        world.run(12s);
        CHECK(world.count(Kind::SameIdOnLink) == 1);
        const int before = b.commands;
        CHECK(world.command() == Why::SameId);
        world.run(1s);
        CHECK(b.commands == before);
    }
}

// The way to the vehicle may be dead while its heartbeat still comes (#200)

namespace {
struct TwoWays : WaysWorld
{
    Craft &vehicle = craft();
    Way &a = way(vehicle), &b = way(vehicle);
    int sent = 0;

    /// A command every second
    void commandsFor(int seconds)
    {
        for (int i = 0; i < seconds; ++i) {
            run(1s);
            CHECK(command() == Why::Sent);
            ++sent;
        }
    }
    int used() const { return engine.vehicle(1)->link; }
};
} // namespace

TEST_CASE("ways: when only the way to the vehicle is dead, the other one is used, and that stays so")
{
    TwoWays world;
    SUBCASE("fast") {}
    SUBCASE("slow") { world.a.there = world.a.back = 300ms; world.b.there = world.b.back = 400ms; }
    world.run(2s);
    world.commandsFor(10);
    REQUIRE(world.used() == world.a.id);
    world.a.up = false;
    world.run(2s);
    CHECK(world.used() == world.a.id);                  // not after the first answer that is missing
    world.run(2500ms);
    REQUIRE(world.used() == world.b.id);
    CHECK(world.count(Kind::LinkChanged) == 1);
    CHECK(world.events.back().link == world.b.id);
    CHECK(world.events.back().text == "the vehicle does not hear us on the other link");
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    const int before = world.b.commands;
    world.commandsFor(10);
    world.run(1s);
    CHECK(world.b.commands == before + 10);

    world.a.up = true;                                  // whole again: no reason to change back
    world.commandsFor(30);
    CHECK(world.used() == world.b.id);
    CHECK(world.count(Kind::LinkChanged) == 1);

    world.b.up = false;                                 // but there is, now
    world.run(4500ms);
    CHECK(world.used() == world.a.id);
    CHECK(world.count(Kind::LinkChanged) == 2);
    CHECK(world.count(Kind::VehicleLost) == 0);
    CHECK(world.count(Kind::SameIdOnLink) == 0);
    world.run(1s);
    CHECK(world.commands() <= world.sent);              // nothing is sent twice
}

TEST_CASE("ways: when a way is dead in both directions the other one is used, as before")
{
    TwoWays world;
    world.commandsFor(10);
    world.a.up = world.a.down = false;
    world.run(4600ms);
    CHECK(world.used() == world.b.id);
    CHECK(world.count(Kind::LinkChanged) == 1);
    CHECK(world.count(Kind::VehicleLost) == 0);
    world.a.up = world.a.down = true;
    world.commandsFor(20);
    CHECK(world.used() == world.b.id);
    world.b.up = false;                                 // the first one is known again to lead to the same vehicle
    world.run(4600ms);
    CHECK(world.used() == world.a.id);
}

TEST_CASE("ways: when the vehicle hears us on no way, the one that is used stays, and the first that is whole is taken")
{
    TwoWays world;
    world.commandsFor(10);
    world.a.up = world.b.up = false;
    world.commandsFor(30);                              // it still goes out: there is no better way
    CHECK(world.used() == world.a.id);
    CHECK(world.count(Kind::LinkChanged) == 0);
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    world.b.up = true;
    world.run(2s);
    CHECK(world.used() == world.b.id);
    CHECK(world.count(Kind::LinkChanged) == 1);
}

TEST_CASE("ways: a vehicle that never answers TIMESYNC is judged by its heartbeat only")
{
    TwoWays world;
    world.vehicle.saysTime = false;
    world.commandsFor(10);
    world.a.up = false;
    world.commandsFor(20);
    CHECK(world.used() == world.a.id);
    CHECK(world.count(Kind::LinkChanged) == 0);
    world.a.down = false;
    world.run(4600ms);
    CHECK(world.used() == world.b.id);
}

TEST_CASE("ways: a way that is deaf is not left for one that may lead to another vehicle")
{
    WaysWorld world;
    Craft &one = world.craft({.number = 1});
    Craft two{.number = 2};
    SUBCASE("the first one is deaf before it could say its number") {}
    SUBCASE("neither has a number") { one.number = two.number = 0; two.clock = one.clock; }
    Way &a = world.way(one);
    world.run(3s);
    if (one.number) {
        a.up = false;
    }
    Way &b = world.way(world.craft(two));
    world.run(10s);
    a.up = false;
    for (int i = 0; i < 30; ++i) {
        world.run(1s);
        (void) world.command();
    }
    CHECK(world.engine.vehicle(1)->link == a.id);
    CHECK(b.commands == 0);
    CHECK(world.count(Kind::LinkChanged) == 0);
}

TEST_CASE("ways: the second radio comes when the first one is deaf already, and the number is known from before")
{
    WaysWorld world;
    Craft &craft = world.craft();
    Way &a = world.way(craft);
    world.run(3s);
    CHECK(world.engine.send(dh::requestMessage(1, MAVLINK_MSG_ID_AUTOPILOT_VERSION)));     // as Params does
    world.run(2s);
    a.up = false;
    world.run(10s);
    Way &b = world.way(craft);
    world.run(6s);
    CHECK(world.engine.vehicle(1)->link == b.id);
    CHECK(world.command() == Why::Sent);
    world.run(1s);
    CHECK(b.commands == 1);
}

TEST_CASE("ways: after a pause of the engine no way is taken for a deaf one")
{
    TwoWays world;
    world.commandsFor(10);
    world.now += 3s;                                    // less than what makes the heartbeat a lost one
    world.run(20s);
    CHECK(world.count(Kind::LinkChanged) == 0);
}

TEST_CASE("ways: after a pause of the engine the slower way is not taken for a deaf one because the other one answers first")
{
    for (const auto pause : {3000ms, 10000ms}) {
        for (auto before = 0ms; before < 1000ms; before += 100ms) {     // since the engine has asked
            for (const auto slower : {0ms, 100ms}) {
                CAPTURE(pause.count());
                CAPTURE(before.count());
                CAPTURE(slower.count());
                TwoWays world;
                world.run(2s);
                REQUIRE(world.used() == world.a.id);
                world.a.back = slower;
                world.commandsFor(5);
                world.run(before);
                // The vehicle speaks on, and what it says waits for the engine
                for (auto passed = 0ms; passed < pause; passed += 1000ms) {
                    for (Way &way : world.ways) {
                        way.toEngine.push_back({world.now + passed + way.back, way.speaks.heartbeat()});
                    }
                }
                world.now += pause;
                world.run(20s);
                CHECK(world.used() == world.a.id);
                CHECK(world.count(Kind::LinkChanged) == 0);
                CHECK(world.count(Kind::VehicleLost) == 0);
            }
        }
    }
}

TEST_CASE("ways: both ways are silent for 3 s, then the one that is used is dead towards the vehicle: the other one is used")
{
    for (auto phase = 0ms; phase < 1000ms; phase += 100ms) {        // of the silence, to the heartbeats
        CAPTURE(phase.count());
        TwoWays world;
        world.commandsFor(10);
        world.run(phase);
        const int used = world.used();
        Way &dead = used == world.a.id ? world.a : world.b, &alive = used == world.a.id ? world.b : world.a;
        world.a.up = world.a.down = world.b.up = world.b.down = false;
        world.run(3s);                                  // the heartbeat is lost, 3.5 s, but the way is not taken for a silent one
        world.a.down = world.b.up = world.b.down = world.a.up = true;
        dead.up = false;
        world.run(10s);
        CHECK(world.used() == alive.id);
        const int before = alive.commands;
        for (int i = 0; i < 10; ++i) {
            CHECK(world.command() == Why::Sent);
            world.run(1s);
        }
        CHECK(alive.commands == before + 10);
    }
}

// After a long silence the engine does not know any more who is on a way, and one that is deaf cannot say it (#232)

namespace {
struct Silence : TwoWays
{
    /// Both ways are silent that long, then the first one is dead towards the vehicle
    void silentFor(std::chrono::milliseconds time)
    {
        a.up = a.down = b.up = b.down = false;
        run(time);
        a.down = b.up = b.down = true;
    }
    /// Ten commands; how many of them have come on the second way
    int commandsOnB()
    {
        const int before = b.commands;
        for (int i = 0; i < 10; ++i) {
            CHECK(command() == Why::Sent);
            run(1s);
        }
        return b.commands - before;
    }
};
} // namespace

TEST_CASE("ways: both ways are silent for long, then the one that is used is dead towards the vehicle: the other one is used")
{
    for (const auto silence : {4s, 5s, 10s, 30s}) {
        for (auto phase = 0ms; phase < 1000ms; phase += 100ms) {    // of the silence, to the heartbeats
            CAPTURE(silence.count());
            CAPTURE(phase.count());
            Silence world;
            world.commandsFor(10);
            REQUIRE(world.used() == world.a.id);
            world.run(phase);
            world.silentFor(silence);
            world.run(10s);
            CHECK(world.used() == world.b.id);
            CHECK(world.commandsOnB() == 10);
            CHECK(world.count(Kind::LinkChanged) == 1);
            CHECK(world.count(Kind::VehicleDeaf) == 0);
            CHECK_FALSE(world.engine.vehicle(1)->deaf);
        }
    }
}

TEST_CASE("ways: after the silence the deaf way is heard first, though it was not the one that was used")
{
    Silence world;
    world.b.back = 100ms;
    world.commandsFor(5);
    world.a.up = world.a.down = false;                  // so the second one is used
    world.run(5s);
    world.a.up = world.a.down = true;
    world.commandsFor(5);
    REQUIRE(world.used() == world.b.id);
    world.run(500ms);                                   // so that no heartbeat is still on the slower way when the silence ends
    world.silentFor(10s);
    world.run(1500ms);
    REQUIRE(world.used() == world.a.id);
    world.run(10s);
    CHECK(world.used() == world.b.id);
    CHECK(world.commandsOnB() == 10);
}

TEST_CASE("ways: after the silence nobody knows who is on the way that is whole: it is not used, and that is said")
{
    Silence world;
    Craft &other = world.craft({.number = 2, .clock = 200s});
    bool known = false;
    world.commandsFor(10);
    SUBCASE("it does not say its number") { world.vehicle.saysNumber = false; }
    SUBCASE("it says another one") { world.b.craft = &other; known = true; }
    world.silentFor(10s);
    world.run(10s);
    CHECK(world.used() == world.a.id);
    CHECK(world.commandsOnB() == 0);
    CHECK(world.count(Kind::LinkChanged) == 0);
    CHECK(world.count(Kind::VehicleDeaf) == 1);         // once
    CHECK(world.engine.vehicle(1)->deaf);
    if (known) {
        return;
    }
    world.vehicle.saysNumber = true;                    // it is the same one after all
    world.run(12s);
    CHECK(world.used() == world.b.id);
    CHECK(world.commandsOnB() == 10);
    CHECK_FALSE(world.engine.vehicle(1)->deaf);
}

TEST_CASE("ways: after the silence somebody without a number has answered on the way that is used: the old number says nothing")
{
    Silence world;
    Craft &other = world.craft({.number = 0, .clock = 100s});
    world.commandsFor(10);
    world.a.craft = &other;
    world.a.up = world.a.down = world.b.up = world.b.down = false;
    world.run(10s);
    world.a.up = world.a.down = world.b.up = world.b.down = true;
    world.run(5s);
    CHECK(world.command() == Why::Sent);
    world.a.up = false;
    world.run(10s);
    CHECK(world.used() == world.a.id);
    CHECK(world.commandsOnB() == 0);
    CHECK(world.count(Kind::VehicleDeaf) == 1);
}

TEST_CASE("ways: a deaf way is over when the vehicle hears us there again, and is not said when no way is whole")
{
    Silence world;
    world.vehicle.saysNumber = false;
    world.commandsFor(10);
    world.a.up = false;
    world.run(10s);
    CHECK(world.count(Kind::VehicleDeaf) == 1);
    world.a.up = true;
    world.run(3s);
    CHECK_FALSE(world.engine.vehicle(1)->deaf);
    world.run(10s);
    world.a.up = world.b.up = false;
    world.run(20s);
    CHECK(world.count(Kind::VehicleDeaf) == 1);
    CHECK(world.count(Kind::LinkChanged) == 0);
}

// That nobody is asked any more is no answer: a way stays deaf until the vehicle hears us there (#240)

namespace {
struct Deaf : Silence
{
    int arrived = 0;                            ///< commands on the first way, before it was dead

    /// The first way is used and dead towards the vehicle, and nobody knows who is on the second one
    Deaf()
    {
        vehicle.saysNumber = false;
        commandsFor(10);
        a.up = false;
        run(10s);
        REQUIRE(used() == a.id);
        REQUIRE(count(Kind::VehicleDeaf) == 1);
        REQUIRE(engine.vehicle(1)->deaf);
        arrived = a.commands;
    }
    void staysDeafFor(std::chrono::seconds time)
    {
        for (auto passed = 0s; passed < time; ++passed) {
            CAPTURE(passed.count());
            CHECK(engine.vehicle(1)->deaf);
            CHECK(used() == a.id);
            run(1s);
        }
        CHECK(engine.vehicle(1)->deaf);
        CHECK(count(Kind::VehicleDeaf) == 1);           // once
        CHECK(count(Kind::VehicleLost) == 0);
        CHECK(a.commands == arrived);
    }
    void isOverWhenItHearsUs()
    {
        a.up = true;
        run(3s);
        CHECK_FALSE(engine.vehicle(1)->deaf);
        CHECK(command() == Why::Sent);
        run(10s);
        CHECK(a.commands == arrived + 1);
        CHECK_FALSE(engine.vehicle(1)->deaf);
        CHECK(count(Kind::VehicleDeaf) == 1);
    }
};
} // namespace

TEST_CASE("ways: a deaf way stays deaf when the other one falls silent")
{
    Deaf world;
    world.b.up = world.b.down = false;
    world.staysDeafFor(30s);
    world.isOverWhenItHearsUs();
    const int asked = world.a.timeAsked;                // with one way again nothing, as before
    world.run(10s);
    CHECK(world.a.timeAsked == asked);
}

TEST_CASE("ways: a deaf way stays deaf when the link of the other one is removed")
{
    Deaf world;
    world.engine.removeLink(world.b.id);
    world.staysDeafFor(30s);
    world.isOverWhenItHearsUs();
}

TEST_CASE("ways: a deaf way stays deaf after a pause of the engine")
{
    for (const auto pause : {2000ms, 2500ms, 3000ms}) {
        for (auto phase = 0ms; phase < 1000ms; phase += 200ms) {
            CAPTURE(pause.count());
            CAPTURE(phase.count());
            Deaf world;
            world.run(phase);
            // The vehicle speaks on, and what it says waits for the engine
            for (auto passed = 0ms; passed < pause; passed += 1000ms) {
                for (Way &way : world.ways) {
                    way.toEngine.push_back({world.now + passed, way.speaks.heartbeat()});
                }
            }
            world.now += pause;
            world.staysDeafFor(15s);
            world.isOverWhenItHearsUs();
        }
    }
}

TEST_CASE("ways: a vehicle that was deaf and lost is not deaf when it is back")
{
    Deaf world;
    world.a.down = world.b.up = world.b.down = false;
    world.run(10s);
    CHECK(world.engine.vehicle(1)->lost);
    CHECK_FALSE(world.engine.vehicle(1)->deaf);
    world.a.up = world.a.down = true;
    world.run(10s);
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    CHECK_FALSE(world.engine.vehicle(1)->deaf);
    CHECK(world.count(Kind::VehicleDeaf) == 1);
}

// What #235 has left: a number that is lost on the way, and answers that are lost by chance

TEST_CASE("ways: after the silence the number is asked for until it comes, and the deaf way can be left")
{
    Silence world;
    world.commandsFor(10);
    REQUIRE(world.used() == world.a.id);
    world.silentFor(10s);
    world.a.up = true;                                  // whole again
    world.vehicle.saysNumber = false;                   // it answers, but its first four numbers are lost
    world.run(4500ms);
    CHECK(world.engine.vehicle(1)->link == world.a.id);
    world.vehicle.saysNumber = true;
    world.run(1200ms);
    world.a.up = false;                                 // and now it does not hear us there
    world.run(10s);
    CHECK(world.used() == world.b.id);
    CHECK(world.commandsOnB() == 10);
    CHECK(world.count(Kind::VehicleDeaf) == 0);
}

TEST_CASE("ways: a number that was known and does not come any more is not asked for all the time")
{
    Silence world;
    world.commandsFor(10);
    world.silentFor(10s);
    world.a.up = true;
    world.vehicle.saysNumber = false;
    const int before = world.a.numberAsked;
    world.run(60s);
    CHECK(world.a.numberAsked - before >= 10);
    CHECK(world.a.numberAsked - before <= 16);
}

TEST_CASE("ways: a way that loses a quarter of all messages is not taken for a deaf one")
{
    int deaf = 0, changed = 0, asked = 0;
    for (unsigned seed = 1; seed <= 20; ++seed) {
        TwoWays world;
        world.random.seed(seed);
        world.vehicle.saysNumber = false;               // so it could not be left
        world.a.loss = world.b.loss = 0.25;
        world.run(120s);
        deaf += world.count(Kind::VehicleDeaf);
        changed += world.count(Kind::LinkChanged);
        asked += world.a.timeAsked;
    }
    MESSAGE("deaf ", deaf, ", other link ", changed, ", questions that came a second ", asked / 2400.0);
    CHECK(deaf <= 9);                                   // in 40 minutes; 92 when it was asked once a second only
}

TEST_CASE("ways: only a way that is in doubt is asked more often, and only until it is deaf")
{
    TwoWays world;
    SUBCASE("the number is known") {}
    SUBCASE("it is not") { world.vehicle.saysNumber = false; }
    world.commandsFor(10);
    const auto asked = [&](std::chrono::seconds time) {
        const int before = world.a.timeAsked;
        world.run(time);
        return world.a.timeAsked - before;
    };
    CHECK(asked(10s) == 10);
    Craft &silent = world.craft(world.vehicle);         // the same one, but on this way it does not answer any more
    silent.saysTime = false;
    world.a.craft = &silent;
    const int doubt = asked(5s);
    CHECK(doubt >= 10);
    CHECK(doubt <= 14);
    CHECK(asked(20s) <= 20);
}

TEST_CASE("ways: a vehicle that starts again while one way is in doubt is not taken for two")
{
    for (auto phase = 0ms; phase < 1000ms; phase += 100ms) {        // of the start, to the questions
        CAPTURE(phase.count());
        TwoWays world;
        world.vehicle.saysNumber = false;
        world.commandsFor(10);
        world.b.up = false;
        world.run(2s + phase);
        world.vehicle.clock = std::chrono::duration_cast<std::chrono::milliseconds>(world.began - world.now);
        world.b.up = true;
        world.run(10s);
        CHECK(world.count(Kind::SameIdOnLink) == 0);
        CHECK(world.command() == Why::Sent);
    }
}

TEST_CASE("ways: a vehicle that never answers TIMESYNC is not asked more often")
{
    WaysWorld world;
    Craft &craft = world.craft({.saysTime = false});
    Way &a = world.way(craft);
    (void) world.way(craft);
    world.run(20s);
    CHECK(a.timeAsked >= 18);
    CHECK(a.timeAsked <= 21);
}

// What the review of #247 has found

TEST_CASE("ways: a way that loses much is left for one that loses nothing, before too many commands are lost")
{
    int commands = 0, arrived = 0, never = 0;
    double seconds = 0;
    for (unsigned seed = 1; seed <= 100; ++seed) {
        TwoWays world;
        world.random.seed(seed);
        world.commandsFor(10);
        world.a.loss = 0.4;
        const int before = world.commands();
        double left = 0;
        for (int i = 1; i <= 60; ++i) {
            CHECK(world.command() == Why::Sent);        // each one once
            ++commands;
            world.run(1s);
            if (left == 0 && world.used() == world.b.id) {
                left = i;
            }
        }
        arrived += world.commands() - before;
        never += left == 0;
        seconds += left;
    }
    const double share = 100.0 * arrived / commands;
    MESSAGE("left after ", seconds / 100, " s, never ", never, ", commands that came ", share, " %");
    CHECK(never == 0);
    CHECK(seconds / 100 <= 9);
    CHECK(share >= 94);
}

TEST_CASE("ways: between two ways that are equally bad there is no going to and fro")
{
    int changed = 0;
    for (unsigned seed = 1; seed <= 20; ++seed) {
        TwoWays world;
        world.random.seed(seed);
        world.commandsFor(10);
        world.a.loss = world.b.loss = 0.25;
        world.run(120s);
        changed += world.count(Kind::LinkChanged);
    }
    MESSAGE("other link ", changed, " times in 40 minutes");
    CHECK(changed <= 40);                               // once a minute
}

TEST_CASE("ways: a way that loses much is not left for a worse one, nor for one that may lead to another vehicle")
{
    TwoWays world;
    bool unknown = false;
    SUBCASE("a worse one") {}
    SUBCASE("nobody knows who is there") { world.vehicle.saysNumber = false; unknown = true; }
    world.commandsFor(10);
    world.a.loss = unknown ? 0.1 : 0.05;
    world.b.loss = unknown ? 0 : 0.6;
    world.run(120s);
    CHECK(world.used() == world.a.id);
    CHECK(world.count(Kind::LinkChanged) == 0);
}

TEST_CASE("ways: a slow way is not left for a fast one: an answer that is not there yet is not a missing one")
{
    TwoWays world;
    world.a.there = 3300ms;
    world.commandsFor(60);
    CHECK(world.used() == world.a.id);
    CHECK(world.count(Kind::LinkChanged) == 0);
}

TEST_CASE("ways: after a deaf time of 12 s the number is asked for at once")
{
    for (auto phase = 0ms; phase < 1000ms; phase += 100ms) {
        CAPTURE(phase.count());
        Silence world;
        world.commandsFor(10);
        world.run(phase);
        world.a.up = world.a.down = world.b.up = world.b.down = false;
        world.run(10s);
        world.a.down = world.b.down = true;             // both are heard, but hear nothing
        world.run(12s);
        world.b.up = true;
        world.run(4s);
        CHECK(world.used() == world.b.id);
        CHECK(world.commandsOnB() == 10);
    }
}

TEST_CASE("ways: after the silence the same clock in the same round shows that it is the same vehicle, when both ways had said the same number")
{
    Silence world;
    Craft &other = world.craft({.number = 1, .clock = 200s, .saysNumber = false});
    bool same = true;
    SUBCASE("the number is lost on both ways") {}
    SUBCASE("slow, but not too slow") { world.a.there = world.b.back = 60ms; }
    SUBCASE("so slow that the clocks say little") { world.a.there = world.b.back = 400ms; same = false; }
    SUBCASE("another clock") { same = false; }
    world.commandsFor(10);
    REQUIRE(world.used() == world.a.id);
    const bool another = !same && world.a.there == 0ms;
    world.run(500ms);                                   // so that no heartbeat is still on the slower way when the silence ends
    world.a.up = world.a.down = world.b.up = world.b.down = false;
    world.run(10s);
    world.vehicle.saysNumber = false;
    if (another) {
        world.b.craft = &other;
    }
    world.a.up = world.a.down = world.b.up = world.b.down = true;
    world.run(6s);
    CHECK(world.count(Kind::SameIdOnLink) == int(another));
    REQUIRE(world.engine.vehicle(1)->link == world.a.id);
    world.a.up = false;
    world.run(10s);
    CHECK(world.used() == (same ? world.b.id : world.a.id));
    if (same) {
        CHECK(world.commandsOnB() == 10);
        CHECK(world.count(Kind::VehicleDeaf) == 0);
    }
}

TEST_CASE("ways: answers to the questions between two rounds are not compared: the vehicle may have started again between them")
{
    for (auto phase = 0ms; phase < 1000ms; phase += 100ms) {        // of the questions, to the rounds
        for (auto first = 1500ms; first <= 3000ms; first += 250ms) {
            CAPTURE(phase.count());
            CAPTURE(first.count());
            TwoWays world;
            world.vehicle.saysNumber = false;
            world.commandsFor(10);
            world.a.up = world.a.down = world.b.up = world.b.down = false;
            world.run(10s + phase);
            world.a.down = world.b.down = true;         // no clock is known now, and the first questions are lost
            world.run(first);
            world.a.up = true;
            world.run(260ms);
            world.a.up = false;
            world.vehicle.clock = std::chrono::duration_cast<std::chrono::milliseconds>(world.began - world.now);
            world.b.up = true;
            world.run(260ms);
            world.a.up = true;
            world.run(10s);
            CHECK(world.count(Kind::SameIdOnLink) == 0);
        }
    }
}

// The only way is asked too, when Config::askOnlyWay is set (docs/E1_LINK_PLAN_ka.md, 5.3)

namespace {
struct OneWay : WaysWorld
{
    Craft &vehicle = craft();
    Way &a = way(vehicle);

    OneWay() : WaysWorld({.askOnlyWay = true}) {}
    std::optional<dh::Engine::Time> lastAnswer() const { return engine.vehicle(1)->ways.at(0).lastAnswer; }
};
} // namespace

TEST_CASE("ways: the only way is asked for the clock once a second, and it is known when the vehicle has answered last")
{
    OneWay world;
    world.run(20s);
    CHECK(world.a.timeAsked >= 18);
    CHECK(world.a.timeAsked <= 21);
    CHECK(world.a.numberAsked == 0);
    CHECK(world.a.commands == 0);
    REQUIRE(world.lastAnswer());
    CHECK(world.now - *world.lastAnswer() <= 1s);
    CHECK(world.count(Kind::VehicleDeaf) == 0);
}

TEST_CASE("ways: an answer counts for the address that was asked, not for another one of the same link")
{
    OneWay world;
    world.run(10s);
    world.a.wire->handler->received(world.a.speaks.heartbeat(), 7);
    world.run(100ms);
    const auto vehicle = world.engine.vehicle(1);
    REQUIRE(vehicle->ways.size() == 2);
    for (const auto &way : vehicle->ways) {
        CHECK(way.lastAnswer.has_value() == way.current);
    }
}

TEST_CASE("ways: the only way is deaf: that is said once, and stays so until the vehicle answers")
{
    OneWay world;
    world.run(10s);
    world.a.up = false;
    world.run(2400ms);
    CHECK_FALSE(world.engine.vehicle(1)->deaf);
    world.run(2600ms);
    CHECK(world.engine.vehicle(1)->deaf);
    REQUIRE(world.lastAnswer());
    const auto last = *world.lastAnswer();
    CHECK(world.now - last >= 4s);
    world.run(60s);
    CHECK(world.engine.vehicle(1)->deaf);
    CHECK(world.count(Kind::VehicleDeaf) == 1);
    CHECK(world.lastAnswer() == last);
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    world.a.up = true;
    world.run(2s);
    CHECK_FALSE(world.engine.vehicle(1)->deaf);
}

TEST_CASE("ways: one answer by chance, or a loss, does not end the questions on the only way: it is seen again that it is deaf")
{
    OneWay world;
    world.run(10s);
    world.a.up = false;
    world.run(10s);
    REQUIRE(world.count(Kind::VehicleDeaf) == 1);
    SUBCASE("one answer") {
        world.a.up = true;
        world.run(1s);
        world.a.up = false;
    }
    SUBCASE("lost and back") {
        world.a.down = false;
        world.run(10s);
        CHECK(world.engine.vehicle(1)->lost);
        world.a.down = true;
        world.run(1s);
        CHECK_FALSE(world.engine.vehicle(1)->lost);
        CHECK_FALSE(world.lastAnswer());                // who is there now has not answered
    }
    CHECK_FALSE(world.engine.vehicle(1)->deaf);
    world.run(6s);
    CHECK(world.engine.vehicle(1)->deaf);
    CHECK(world.count(Kind::VehicleDeaf) == 2);
}

TEST_CASE("ways: a vehicle that never answers TIMESYNC on its only way is not said to be deaf, nor to have answered")
{
    OneWay world;
    world.vehicle.saysTime = false;
    world.run(60s);
    CHECK_FALSE(world.engine.vehicle(1)->deaf);
    CHECK(world.count(Kind::VehicleDeaf) == 0);
    CHECK_FALSE(world.lastAnswer());
    CHECK(world.a.timeAsked >= 58);
    CHECK(world.a.timeAsked <= 61);
}

TEST_CASE("ways: a pause of the engine or a quarter of loss does not make the only way look deaf")
{
    int deaf = 0;
    for (unsigned seed = 1; seed <= 20; ++seed) {
        OneWay world;
        world.random.seed(seed);
        world.run(10s);
        for (auto passed = 0ms; passed < 5000ms; passed += 1000ms) {
            world.a.toEngine.push_back({world.now + passed, world.a.speaks.heartbeat()});
        }
        world.now += 5s;
        world.run(3s);
        CHECK(world.count(Kind::VehicleDeaf) == 0);
        world.a.loss = 0.25;
        world.run(120s);
        deaf += world.count(Kind::VehicleDeaf);
    }
    MESSAGE("deaf ", deaf, " times in 40 minutes");
    CHECK(deaf <= 9);
}

TEST_CASE("ways: when the vehicle hears us on neither of two ways, that is said too")
{
    WaysWorld world({.askOnlyWay = true});
    Craft &craft = world.craft();
    Way &a = world.way(craft), &b = world.way(craft);
    world.run(10s);
    a.up = b.up = false;
    world.run(6s);
    CHECK(world.engine.vehicle(1)->deaf);
    CHECK(world.count(Kind::VehicleDeaf) == 1);
    b.up = true;
    world.run(6s);
    CHECK(world.engine.vehicle(1)->link == b.id);
    CHECK_FALSE(world.engine.vehicle(1)->deaf);
}

TEST_CASE("ways: when nothing comes any more the vehicle is lost, and not said to be deaf before that")
{
    for (const int ways : {1, 2}) {
        for (auto phase = 0ms; phase < 1000ms; phase += 100ms) {    // of the silence, to the heartbeats
            CAPTURE(ways);
            CAPTURE(phase.count());
            WaysWorld world({.askOnlyWay = true});
            Craft &craft = world.craft();
            for (int i = 0; i < ways; ++i) {
                (void) world.way(craft);
            }
            world.run(10s + phase);
            for (Way &way : world.ways) {
                way.up = way.down = false;
            }
            world.run(10s);
            CHECK(world.engine.vehicle(1)->lost);
            CHECK(world.count(Kind::VehicleLost) == 1);
            CHECK(world.count(Kind::VehicleDeaf) == 0);
        }
    }
}

// PX4 refuses an upload for 5.4 s when the way has changed in the middle of another one (docs/B11_DUAL_LINK_PLAN_ka.md): a change
// after less than that leaves it no time to begin again (#224)

TEST_CASE("ways: the way that was just taken does not answer: not left again within 5.4 s while the heartbeat comes there")
{
    for (auto phase = 0ms; phase < 1000ms; phase += 100ms) {
        CAPTURE(phase.count());
        TwoWays world;
        world.commandsFor(10);
        world.run(phase);
        REQUIRE(world.used() == world.a.id);
        world.a.up = false;
        for (int i = 0; i < 500 && world.used() == world.a.id; ++i) {
            world.run(20ms);
        }
        REQUIRE(world.used() == world.b.id);
        world.a.up = true;
        world.b.up = false;
        world.run(5400ms);
        CHECK(world.used() == world.b.id);
        world.run(5s);
        CHECK(world.used() == world.a.id);              // but it is left
        CHECK(world.count(Kind::LinkChanged) == 2);
        CHECK(world.count(Kind::VehicleLost) == 0);
    }
}

TEST_CASE("ways: both ways lose 20 %: a way whose heartbeat comes is not left within 5.4 s after a change")
{
    int changes = 0;
    for (unsigned seed = 1; seed <= 4; ++seed) {
        TwoWays world;
        world.random.seed(seed);
        world.run(10s);
        world.a.loss = world.b.loss = 0.2;
        size_t seen = world.events.size();
        std::optional<dh::Engine::Time> last;
        int early = 0;
        for (int i = 0; i < 50 * 60 * 50; ++i) {        // 50 min
            world.run(20ms);
            for (; seen < world.events.size(); ++seen) {
                if (world.events[seen].kind != Kind::LinkChanged) {
                    continue;
                }
                // Without a heartbeat it is left as before
                early += last && world.now - *last < 5400ms && world.events[seen].text != "the vehicle is not heard on the other link";
                last = world.now;
                ++changes;
            }
        }
        CAPTURE(seed);
        CHECK(early == 0);
    }
    CHECK(changes > 40);                                // or this proves nothing
}


TEST_CASE("ways: the way that was just taken does not answer: the order to stop the motors also goes to the one that would be taken")
{
    for (auto phase = 0ms; phase < 1000ms; phase += 100ms) {
        CAPTURE(phase.count());
        TwoWays world;
        world.commandsFor(10);
        world.run(phase);
        REQUIRE(world.used() == world.a.id);
        world.a.up = false;
        for (int i = 0; i < 500 && world.used() == world.a.id; ++i) {
            world.run(20ms);
        }
        REQUIRE(world.used() == world.b.id);
        world.a.up = true;
        world.b.up = false;
        world.run(5300ms);
        REQUIRE(world.used() == world.b.id);            // kStaysAfterChange
        const int before = world.a.commands;
        SUBCASE("another command waits, as an upload has to") {
            CHECK(world.command() == Why::Sent);
            world.run(100ms);
            CHECK(world.a.commands == before);
        }
        SUBCASE("to stop the motors does not") {
            CHECK(world.stop() == Why::Sent);
            world.run(100ms);
            CHECK(world.a.commands == before + 1);
            CHECK(world.used() == world.b.id);          // the way itself is changed when its time has come
            CHECK(world.count(Kind::LinkChanged) == 1);
        }
    }
}

TEST_CASE("ways: while the way in use answers, the order to stop the motors goes only there")
{
    TwoWays world;
    world.commandsFor(10);
    world.run(100ms);                                   // the last of them has arrived
    REQUIRE(world.used() == world.a.id);
    const int a = world.a.commands, b = world.b.commands;
    CHECK(world.stop() == Why::Sent);
    world.run(100ms);
    CHECK(world.a.commands == a + 1);
    CHECK(world.b.commands == b);
}

TEST_CASE("ways: the pilot can choose the way, and it stays while the vehicle is heard there")
{
    TwoWays world;
    world.commandsFor(10);
    REQUIRE(world.used() == world.a.id);
    CHECK(world.engine.useLink(1, world.b.id));
    CHECK(world.used() == world.b.id);
    CHECK(world.count(Kind::LinkChanged) == 1);
    CHECK(world.events.back().link == world.b.id);
    CHECK(world.events.back().text == "it was chosen by hand");
    const int before = world.b.commands;
    world.commandsFor(20);
    world.run(1s);
    CHECK(world.b.commands == before + 20);
    CHECK(world.used() == world.b.id);

    CHECK(world.engine.useLink(1, world.b.id));         // it is that one already
    CHECK(world.count(Kind::LinkChanged) == 1);

    world.b.up = world.b.down = false;                  // chosen or not: a dead one is left
    world.run(4600ms);
    CHECK(world.used() == world.a.id);
    CHECK(world.count(Kind::VehicleLost) == 0);
}

TEST_CASE("ways: the pilot takes the way that the engine was about to take: nothing is held back any more, and the choice stays as long as one of the engine")
{
    TwoWays world;
    world.commandsFor(10);
    REQUIRE(world.used() == world.a.id);
    world.a.up = false;
    for (int i = 0; i < 500 && world.used() == world.a.id; ++i) {
        world.run(20ms);
    }
    REQUIRE(world.used() == world.b.id);
    world.a.up = true;
    world.b.up = false;
    world.run(5300ms);
    REQUIRE(world.used() == world.b.id);                // kStaysAfterChange: the engine holds a back
    CHECK(world.engine.useLink(1, world.a.id));
    const auto chosen = world.now;
    const int before = world.a.commands;
    CHECK(world.stop() == Why::Sent);                   // once: there is no way held back that it would go to as well
    world.run(100ms);
    CHECK(world.a.commands == before + 1);

    // Now that one fails, and the other works again. The time that a way stays counts from the choice of the pilot
    world.a.up = false;
    world.b.up = true;
    for (int i = 0; i < 1000 && world.used() == world.a.id; ++i) {
        world.run(20ms);
    }
    REQUIRE(world.used() == world.b.id);
    CHECK(world.now - chosen >= 6s);
}

TEST_CASE("ways: a way on which the vehicle is not heard cannot be chosen")
{
    TwoWays world;
    world.commandsFor(10);
    CHECK_FALSE(world.engine.useLink(2, world.b.id));   // no such vehicle
    CHECK_FALSE(world.engine.useLink(1, 77));           // no such link
    world.b.down = false;
    world.run(4600ms);
    CHECK_FALSE(world.engine.useLink(1, world.b.id));
    CHECK(world.used() == world.a.id);
    world.a.down = false;
    world.run(4600ms);
    REQUIRE(world.engine.vehicle(1)->lost);
    CHECK_FALSE(world.engine.useLink(1, world.a.id));
    CHECK(world.count(Kind::LinkChanged) == 0);
}

TEST_CASE("ways: while two vehicles have one id no way can be chosen: nobody knows which of them would be meant")
{
    WaysWorld world;
    const Way &a = world.way(world.craft({.number = 1}));
    const Way &b = world.way(world.craft({.number = 2}));
    world.run(3s);
    REQUIRE(world.engine.vehicle(1)->sameId);
    REQUIRE(world.engine.vehicle(1)->link == a.id);
    CHECK_FALSE(world.engine.useLink(1, b.id));
    CHECK(world.engine.vehicle(1)->link == a.id);
    CHECK(world.command() == Why::SameId);
}

TEST_CASE("ways: when the vehicle does not hear us and the engine does not know who is on the other way, the pilot can choose it")
{
    WaysWorld world;
    Craft &one = world.craft({.number = 0, .saysNumber = false, .saysTime = false});
    Way &a = world.way(one);
    world.run(5s);
    Craft &same = world.craft({.number = 0, .saysNumber = false});
    Way &b = world.way(same);
    world.run(3s);
    one.saysTime = true;
    world.run(3s);
    a.up = false;
    world.run(6s);
    INFO("deaf: ", world.engine.vehicle(1)->deaf, ", on ", world.engine.vehicle(1)->link);
    REQUIRE(world.engine.vehicle(1)->link == a.id);
    REQUIRE(world.engine.vehicle(1)->deaf);
    CHECK(world.engine.useLink(1, b.id));
    CHECK_FALSE(world.engine.vehicle(1)->deaf);
    CHECK(world.command() == Why::Sent);
    world.run(10s);
    CHECK(world.engine.vehicle(1)->link == b.id);
    CHECK(b.commands == 1);
}
