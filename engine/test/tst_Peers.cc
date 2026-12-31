#include <doctest.h>

#include "Fake.h"

using namespace fake;
using Kind = dh::Engine::Event::Kind;

// Many addresses on one link, as with UDP

namespace {
struct ManyWorld : World
{
    std::shared_ptr<Wire> wire;
    int id = 0;
    ManyWorld()
    {
        std::tie(wire, id) = link();
        wire->many = true;
    }
};
} // namespace

TEST_CASE("the heartbeat goes to every address, a command only to the one of its vehicle")
{
    ManyWorld world;
    Vehicle one{.systemId = 1}, two{.systemId = 2};
    world.pass(2s);
    CHECK(world.wire->sent.empty());                    // nobody has spoken yet
    world.pass(5s, [&]() {
        world.wire->handler->received(one.heartbeat(), 1);
        world.wire->handler->received(two.heartbeat(), 2);
    });
    for (const dh::Transport::Peer peer : {1u, 2u}) {
        CAPTURE(peer);
        const auto sent = world.wire->takeSent(peer);
        CHECK(sent.size() >= 4);
        for (size_t i = 0; i < sent.size(); ++i) {
            CHECK(sent[i].msgid == MAVLINK_MSG_ID_HEARTBEAT);
        }
    }

    CHECK(world.engine.send(commandTo(2)));
    CHECK(world.wire->takeSent(1).empty());
    REQUIRE(world.wire->takeSent(2).size() == 1);
    CHECK(world.engine.send(commandTo(1)));
    CHECK(world.wire->takeSent(1).size() == 1);
    CHECK(world.wire->takeSent(2).empty());

    CHECK(world.engine.send(commandTo(0)));             // to all
    CHECK(world.wire->takeSent(1).size() == 1);
    CHECK(world.wire->takeSent(2).size() == 1);
    CHECK_FALSE(world.engine.send(commandTo(3)));
    CHECK(world.wire->sent.empty());
}

TEST_CASE("a vehicle that moves gets commands at its new address when the old one has been silent for 5 s")
{
    using Why = dh::Engine::Sent::Why;
    ManyWorld world;
    Vehicle vehicle;
    world.wire->handler->received(vehicle.heartbeat(), 1);
    world.wire->handler->received(vehicle.text("somebody with this id"), 2);    // only the heartbeat says where it is
    CHECK(world.engine.send(commandTo(1)));
    CHECK(world.wire->takeSent(1).size() == 1);
    CHECK(world.wire->takeSent(2).empty());

    const auto speaks = [&]() { world.wire->handler->received(vehicle.heartbeat(), 2); };
    speaks();                                           // it has moved, or it is another one: nobody knows yet
    CHECK(world.engine.send(commandTo(1)).why == Why::TwoAddresses);
    CHECK(world.wire->sent.empty());
    world.pass(4900ms, speaks);
    CHECK(world.engine.send(commandTo(1)).why == Why::TwoAddresses);
    CHECK(world.wire->takeSent(1).size() == 5);         // the heartbeat goes to both
    CHECK(world.wire->takeSent(2).size() == 5);
    world.pass(100ms, speaks);
    world.wire->sent.clear();
    CHECK(world.engine.send(commandTo(1)));
    CHECK(world.wire->takeSent(1).empty());
    CHECK(world.wire->takeSent(2).size() == 1);
    CHECK(world.engine.vehicles().size() == 1);
    CHECK(world.count(Kind::SameIdOnLink) == 0);
    CHECK(world.count(Kind::VehicleLost) == 0);
}

TEST_CASE("the first heartbeat of a second vehicle with the same id gets it no command")
{
    ManyWorld world;
    Vehicle one, two;
    world.pass(3s, [&]() { world.wire->handler->received(one.heartbeat(), 1); });
    world.wire->handler->received(two.heartbeat(), 2);
    world.wire->sent.clear();
    CHECK_FALSE(world.engine.send(commandTo(1)));
    CHECK(world.wire->sent.empty());
    // It was only this one: the first vehicle keeps its address
    world.pass(5s, [&]() { world.wire->handler->received(one.heartbeat(), 1); });
    world.wire->sent.clear();
    CHECK(world.engine.send(commandTo(1)));
    CHECK(world.wire->takeSent(1).size() == 1);
    CHECK(world.wire->takeSent(2).empty());
}

TEST_CASE("a second vehicle with the same id is noticed also when its heartbeat is rare")
{
    for (const int every : {5, 6, 9, 12, 20}) {
        for (const bool rareFirst : {false, true}) {
            CAPTURE(every);
            CAPTURE(rareFirst);
            ManyWorld world;
            Vehicle often, rare;
            int second = 0;
            const auto both = [&]() {
                if (second++ % every == 0 && rareFirst) {
                    world.wire->handler->received(rare.heartbeat(), 2);
                }
                world.wire->handler->received(often.heartbeat(), 1);
                if ((second - 1) % every == 0 && !rareFirst) {
                    world.wire->handler->received(rare.heartbeat(), 2);
                }
            };
            world.pass(std::chrono::seconds(3 * every), both);
            CHECK(world.count(Kind::SameIdOnLink) >= 1);
            // From here on it is known how rare: no going on and off, and no gap for a command
            world.events.clear();
            for (int i = 0; i < 4 * every; ++i) {
                world.pass(1s, both);
                CHECK_FALSE(world.engine.send(commandTo(1)));
                CHECK(world.engine.vehicle(1)->sameId);
            }
            CHECK(world.events.empty());
            CHECK(world.wire->forgotten.empty());
            // It ends all the same
            world.pass(60s, [&]() { world.wire->handler->received(often.heartbeat(), 1); });
            CHECK(world.count(Kind::SameIdEnded) == 1);
            world.wire->sent.clear();
            CHECK(world.engine.send(commandTo(1)));
            CHECK(world.wire->takeSent(1).size() == 1);
        }
    }
}

TEST_CASE("two vehicles with one id: the mode stays the one of the first, and the vehicle says it")
{
    ManyWorld world;
    Vehicle one{.mode = 4}, two{.mode = 9};
    world.wire->handler->received(one.heartbeat(), 1);
    std::vector<uint32_t> modes;
    const auto both = [&]() {
        world.wire->handler->received(two.heartbeat(), 2);
        modes.push_back(world.engine.vehicle(1)->customMode);
        world.wire->handler->received(one.heartbeat(), 1);
        modes.push_back(world.engine.vehicle(1)->customMode);
    };
    CHECK_FALSE(world.engine.vehicle(1)->sameId);
    world.pass(10s, both);
    CHECK(modes == std::vector<uint32_t>(modes.size(), 4));
    CHECK(world.engine.vehicle(1)->sameId);
    CHECK(world.engine.vehicles()[0].sameId);
    one.mode = 5;                                       // its own change is seen
    world.pass(1s, both);
    CHECK(world.engine.vehicle(1)->customMode == 5);
    // The first one is switched off: now it is the other one
    world.pass(6s, [&]() { world.wire->handler->received(two.heartbeat(), 2); });
    CHECK(world.engine.vehicle(1)->customMode == 9);
    CHECK_FALSE(world.engine.vehicle(1)->sameId);
}

TEST_CASE("two vehicles with the same id at two addresses are reported, once as long as it lasts")
{
    ManyWorld world;
    Vehicle one, two;
    const auto both = [&]() {
        world.wire->handler->received(one.heartbeat(), 1);
        world.wire->handler->received(two.heartbeat(), 2);
    };
    world.pass(5s, both);
    REQUIRE(world.count(Kind::SameIdOnLink) == 1);
    CHECK(world.events.back().kind == Kind::SameIdOnLink);
    CHECK(world.events.back().systemId == 1);
    CHECK(world.events.back().link == world.id);
    world.pass(60s, both);
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    world.pass(10s, [&]() { world.wire->handler->received(one.heartbeat(), 1); });      // the other one is switched off
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    world.pass(5s, both);
    CHECK(world.count(Kind::SameIdOnLink) == 2);
    CHECK(world.engine.vehicles().size() == 1);
}

TEST_CASE("while two vehicles have one id, nothing is sent to it; the heartbeat goes to both")
{
    ManyWorld world;
    Vehicle one, two, other{.systemId = 2};
    const auto all = [&]() {
        world.wire->handler->received(one.heartbeat(), 1);
        world.wire->handler->received(two.heartbeat(), 2);
        world.wire->handler->received(other.heartbeat(), 3);
    };
    bool inEvent = true;
    world.engine.onEvent([&](const dh::Engine::Event &event) {
        world.events.push_back(event);
        if (event.kind == Kind::SameIdOnLink) {
            inEvent = bool(world.engine.send(commandTo(1)));
        }
    });
    world.pass(5s, all);
    REQUIRE(world.count(Kind::SameIdOnLink) == 1);
    CHECK_FALSE(inEvent);                               // already there
    world.wire->sent.clear();
    const auto refused = world.engine.send(commandTo(1));
    CHECK_FALSE(refused);
    CHECK(refused.why == dh::Engine::Sent::Why::SameId);
    CHECK(refused.text() == std::string("two vehicles have this id"));
    CHECK(world.wire->sent.empty());

    CHECK(world.engine.send(commandTo(2)));             // the others are not concerned
    CHECK(world.wire->takeSent(3).size() == 1);
    CHECK(world.wire->sent.empty());
    CHECK(world.engine.send(commandTo(0)));             // to all
    for (const dh::Transport::Peer peer : {1u, 2u, 3u}) {
        CHECK(world.wire->takeSent(peer).size() == 1);
    }

    world.pass(30s, all);
    CHECK_FALSE(world.engine.send(commandTo(1)));
    for (const dh::Transport::Peer peer : {1u, 2u}) {
        CAPTURE(peer);
        const auto sent = world.wire->takeSent(peer);
        CHECK(sent.size() == 30);
        CHECK(std::all_of(sent.begin(), sent.end(), [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_HEARTBEAT; }));
    }
    CHECK(world.count(Kind::SameIdEnded) == 0);
}

TEST_CASE("5 s after the last heartbeat from the second address it is over: said, and commands go out again")
{
    ManyWorld world;
    Vehicle one, two;
    dh::Transport::Peer stays = 1, goes = 2;
    SUBCASE("the second one goes") {}
    SUBCASE("the first one goes") { std::swap(stays, goes); }
    world.pass(5s, [&]() {
        world.wire->handler->received(one.heartbeat(), 1);
        world.wire->handler->received(two.heartbeat(), 2);
    });
    REQUIRE(world.count(Kind::SameIdOnLink) == 1);
    const auto rest = [&]() {
        world.wire->handler->received(one.heartbeat(), stays);
        world.wire->handler->received(two.text("no heartbeat"), goes);      // does not count
    };
    world.pass(4900ms, rest);
    CHECK_FALSE(world.engine.send(commandTo(1)));
    CHECK(world.count(Kind::SameIdEnded) == 0);
    world.pass(100ms, rest);
    REQUIRE(world.count(Kind::SameIdEnded) == 1);
    CHECK(world.events.back().kind == Kind::SameIdEnded);
    CHECK(world.events.back().systemId == 1);
    CHECK(world.events.back().link == world.id);
    world.wire->sent.clear();
    CHECK(world.engine.send(commandTo(1)));
    CHECK(world.wire->takeSent(stays).size() == 1);
    CHECK(world.wire->takeSent(goes).empty());
    world.pass(20s, rest);
    CHECK(world.count(Kind::SameIdEnded) == 1);
    CHECK(world.count(Kind::SameIdOnLink) == 1);
}

TEST_CASE("two vehicles with one id: not over when both are silent (#304), but when one of them comes back, or when their link is removed")
{
    ManyWorld world;
    Vehicle one, two;
    const auto both = [&]() {
        world.wire->handler->received(one.heartbeat(), 1);
        world.wire->handler->received(two.heartbeat(), 2);
    };
    world.pass(5s, both);
    REQUIRE(world.count(Kind::SameIdOnLink) == 1);
    SUBCASE("silent") {
        world.pass(5s);
        CHECK(world.engine.vehicle(1)->lost);
        CHECK(world.engine.send(commandTo(1)).why == dh::Engine::Sent::Why::SameId);
        CHECK(world.count(Kind::SameIdEnded) == 0);
        SUBCASE("for long") {
            world.pass(60s);
            CHECK(world.engine.send(commandTo(1)).why == dh::Engine::Sent::Why::SameId);
            CHECK(world.count(Kind::SameIdEnded) == 0);
            return;
        }
        SUBCASE("only one comes back: over when it was alone for 5 s, and not later than 6 s") {
            const auto back = world.now;
            const auto second = [&]() { world.wire->handler->received(two.heartbeat(), 2); };
            while (!world.engine.send(commandTo(1)) && world.now - back < 20s) {
                world.pass(1s, second);
            }
            CHECK(world.now - back >= 5s);
            CHECK(world.now - back <= 6s);
            CHECK(world.wire->takeSent(1).back().msgid == MAVLINK_MSG_ID_HEARTBEAT);
            CHECK(world.wire->takeSent(2).back().msgid == MAVLINK_MSG_ID_COMMAND_LONG);
        }
    }
    SUBCASE("removed") { world.engine.removeLink(world.id); }
    CHECK(world.count(Kind::SameIdEnded) == 1);
}

TEST_CASE("two vehicles with one id on one link: nothing is sent to it on another link either")
{
    ManyWorld world;
    const auto [other, otherId] = world.link();
    Vehicle one, two;
    other->handler->received(one.heartbeat());          // the link that is used
    world.pass(5s, [&]() {
        other->handler->received(one.heartbeat());
        world.wire->handler->received(one.heartbeat(), 1);
        world.wire->handler->received(two.heartbeat(), 2);
    });
    REQUIRE(world.engine.vehicle(1)->link == otherId);
    CHECK(world.engine.send(commandTo(1)).why == dh::Engine::Sent::Why::SameId);
    world.engine.removeLink(world.id);
    CHECK(world.engine.send(commandTo(1)));
}

TEST_CASE("send() says why nothing was sent")
{
    using Why = dh::Engine::Sent::Why;
    ManyWorld world;
    CHECK(world.engine.send(commandTo(1)).why == Why::NoVehicle);
    CHECK(world.engine.send(commandTo(0)).why == Why::NoVehicle);
    Vehicle vehicle;
    world.wire->handler->received(vehicle.heartbeat(), 1);
    CHECK(world.engine.send(commandTo(1)).why == Why::Sent);
    mavlink_message_t unknown{};
    unknown.msgid = 0xFFFFFF;
    CHECK(world.engine.send(unknown).why == Why::UnknownMessage);
    world.wire->takes = false;
    CHECK(world.engine.send(commandTo(1)).why == Why::Refused);
    CHECK(world.engine.send(commandTo(0)).why == Why::Refused);
    world.wire->takes = true;
    world.wire->breaks();
    CHECK(world.engine.send(commandTo(1)).why == Why::LinkClosed);
    CHECK(world.engine.send(commandTo(0)).why == Why::LinkClosed);
    CHECK(world.engine.send(commandTo(9)).why == Why::NoVehicle);
    world.engine.removeLink(world.id);
    CHECK(world.engine.send(commandTo(1)).why == Why::LinkClosed);
    CHECK(world.engine.send(commandTo(0)).why == Why::LinkClosed);
}

TEST_CASE("a vehicle that changes its address is not taken for two")
{
    ManyWorld world;
    Vehicle vehicle;
    dh::Transport::Peer peer = 1;
    const auto speaks = [&]() { world.wire->handler->received(vehicle.heartbeat(), peer); };
    world.pass(5s, speaks);
    const Bytes late = vehicle.heartbeat();
    peer = 2;
    speaks();
    world.wire->handler->received(late, 1);             // was still on its way
    world.pass(5s, speaks);
    peer = 1;                                           // and back
    world.pass(5s, speaks);
    CHECK(world.count(Kind::SameIdOnLink) == 0);
}

TEST_CASE("the command that is sent when a vehicle is found reaches it")
{
    ManyWorld world;
    bool sent = false;
    world.engine.onEvent([&](const dh::Engine::Event &event) { sent = event.kind == Kind::VehicleFound && world.engine.send(commandTo(1)); });
    Vehicle vehicle;
    world.wire->handler->received(vehicle.heartbeat(), 7);
    CHECK(sent);
    CHECK(world.wire->takeSent(7).size() == 1);
}

TEST_CASE("a camera with the id of the vehicle at another address does not get its commands")
{
    ManyWorld world;
    Vehicle vehicle, camera{.componentId = MAV_COMP_ID_CAMERA, .type = MAV_TYPE_CAMERA, .autopilot = MAV_AUTOPILOT_INVALID};
    world.wire->handler->received(vehicle.heartbeat(), 1);
    world.wire->handler->received(camera.heartbeat(), 2);
    CHECK(world.engine.send(commandTo(1)));
    CHECK(world.wire->takeSent(1).size() == 1);
    CHECK(world.wire->takeSent(2).empty());
}

TEST_CASE("an address where no vehicle was ever heard is forgotten after 10 s of silence")
{
    ManyWorld world;
    Vehicle vehicle, camera{.componentId = MAV_COMP_ID_CAMERA, .type = MAV_TYPE_CAMERA, .autopilot = MAV_AUTOPILOT_INVALID};
    const auto speaks = [&]() { world.wire->handler->received(vehicle.heartbeat(), 2); };
    world.wire->handler->received(camera.heartbeat(), 1);       // with the id of the vehicle, but it is not the autopilot
    speaks();
    world.pass(9900ms, speaks);
    CHECK(world.wire->forgotten.empty());
    CHECK(world.wire->takeSent(1).size() == 10);
    world.pass(100ms, speaks);
    CHECK(world.wire->forgotten == std::vector<dh::Transport::Peer>{1});
    (void) world.wire->takeSent(2);
    world.pass(5s, speaks);
    CHECK(world.wire->takeSent(1).empty());
    CHECK(world.wire->takeSent(2).size() == 5);
}

TEST_CASE("when only the way from the vehicle breaks, it goes on hearing the heartbeat and commands")
{
    ManyWorld world;
    Vehicle gone{.systemId = 1}, here{.systemId = 2};
    const auto speaks = [&]() { world.wire->handler->received(here.heartbeat(), 2); };
    world.wire->handler->received(gone.heartbeat(), 1);
    speaks();
    world.pass(30s, speaks);
    CHECK(world.engine.vehicle(1)->lost);
    CHECK(world.wire->forgotten.empty());
    CHECK(world.wire->takeSent(1).size() == 30);
    (void) world.wire->takeSent(2);
    world.pass(600s, speaks);
    CHECK(world.wire->takeSent(1).size() == 600);               // there is no end to it
    (void) world.wire->takeSent(2);
    CHECK(world.engine.send(commandTo(1)));
    CHECK(world.wire->takeSent(1).size() == 1);
    CHECK(world.wire->takeSent(2).empty());

    // Until it is heard somewhere else: from then on its old address is one like any other
    world.wire->handler->received(gone.heartbeat(), 3);
    CHECK(world.count(Kind::VehicleBack) == 1);
    world.pass(100ms, speaks);
    CHECK(world.wire->forgotten == std::vector<dh::Transport::Peer>{1});
    CHECK(world.engine.send(commandTo(1)));
    CHECK(world.wire->takeSent(1).empty());
    CHECK(world.wire->takeSent(3).size() >= 1);
}

TEST_CASE("the only peer of a serial port is never forgotten")
{
    World world;
    const auto [wire, id] = world.link();
    Vehicle vehicle;
    wire->handler->received(vehicle.heartbeat());
    world.pass(60s);
    CHECK(wire->takeSent().size() == 60);
    CHECK(wire->forgotten.empty());
    CHECK(world.engine.send(commandTo(1)));
}

TEST_CASE("pieces from different addresses do not get mixed")
{
    ManyWorld world;
    Vehicle one{.systemId = 1}, two{.systemId = 2};
    const Bytes first = one.heartbeat(), second = two.heartbeat();
    for (size_t i = 0; i < first.size(); ++i) {
        world.wire->handler->received(std::span(first).subspan(i, 1), 1);
        world.wire->handler->received(std::span(second).subspan(i, 1), 2);
    }
    CHECK(world.engine.vehicles().size() == 2);
}

TEST_CASE("every address gets numbers without a gap: the vehicle counts lost messages by them")
{
    ManyWorld world;
    Vehicle one{.systemId = 1}, two{.systemId = 2};
    std::map<int, std::vector<mavlink_message_t>> sent;
    world.pass(8s, [&]() {
        world.wire->handler->received(one.heartbeat(), 1);
        world.wire->handler->received(two.heartbeat(), 2);
        CHECK(world.engine.send(commandTo(1)));
        CHECK(world.engine.send(commandTo(1)));
        CHECK(world.engine.send(commandTo(2)));
    });
    for (const dh::Transport::Peer peer : {1u, 2u}) {
        CAPTURE(peer);
        const auto messages = world.wire->takeSent(peer);
        REQUIRE(messages.size() > 10);
        for (size_t i = 1; i < messages.size(); ++i) {
            CHECK(messages[i].seq == uint8_t(messages[i - 1].seq + 1));
        }
    }
}

TEST_CASE("strangers cannot fill the list, and do not push out a vehicle")
{
    ManyWorld world;
    Vehicle vehicle;
    world.wire->handler->received(vehicle.heartbeat(), 1);
    const Bytes noise{1, 2, 3};
    for (dh::Transport::Peer peer = 2; peer <= 40; ++peer) {
        world.wire->handler->received(noise, peer);
    }
    CHECK(world.wire->forgotten.size() == 24);          // 16 stay
    world.pass(1s);
    CHECK(world.wire->sent.size() == 16);
    CHECK(world.wire->takeSent(1).size() == 1);
    CHECK(world.engine.send(commandTo(1)));
    world.pass(10s, [&]() { world.wire->handler->received(vehicle.heartbeat(), 1); });
    world.wire->sent.clear();
    world.pass(1s);
    CHECK(world.wire->sent.size() == 1);                // only the vehicle is left
}

TEST_CASE("a link that opens again still knows where its vehicles are, and nobody else")
{
    ManyWorld world;
    Vehicle vehicle;
    world.wire->handler->received(vehicle.heartbeat(), 1);
    world.wire->handler->received(Bytes{1, 2, 3}, 2);
    world.wire->breaks();
    CHECK_FALSE(world.engine.send(commandTo(1)));               // closed
    CHECK(world.wire->forgotten == std::vector<dh::Transport::Peer>{2});
    world.pass(1s);
    REQUIRE(world.engine.linkOpen(world.id));
    world.wire->sent.clear();
    world.pass(30s);
    CHECK(world.wire->takeSent(1).size() == 30);
    CHECK(world.wire->sent.empty());
    CHECK(world.engine.send(commandTo(1)));
}

TEST_CASE("half a message from an address does not survive a reopening")
{
    ManyWorld world;
    Vehicle vehicle;
    world.wire->handler->received(vehicle.heartbeat(), 1);
    int texts = 0;
    world.engine.listen({.messageId = MAVLINK_MSG_ID_STATUSTEXT}, [&](const mavlink_message_t &, int) { ++texts; });
    const Bytes text = vehicle.text("hello");
    world.wire->handler->received(std::span(text).first(10), 1);
    world.wire->breaks();
    world.pass(1s);
    world.wire->handler->received(std::span(text).subspan(10), 1);
    CHECK(texts == 0);
    world.wire->handler->received(text, 1);
    CHECK(texts == 1);
}

TEST_CASE("a link that closes while a message of it is read delivers nothing more, and sends to nobody")
{
    ManyWorld world;
    Vehicle vehicle;
    int texts = 0;
    world.wire->handler->received(vehicle.heartbeat(), 1);
    world.engine.listen({.messageId = MAVLINK_MSG_ID_STATUSTEXT}, [&](const mavlink_message_t &, int) {
        ++texts;
        world.wire->breaks();
    });
    Bytes data = vehicle.text("one");
    const Bytes second = vehicle.text("two");
    data.insert(data.end(), second.begin(), second.end());
    world.wire->handler->received(data, 1);
    CHECK(texts == 1);
    CHECK_FALSE(world.engine.send(commandTo(1)));
}

TEST_CASE("sixteen vehicles stay, a seventeenth address does not push one out")
{
    ManyWorld world;
    for (uint8_t id = 1; id <= 17; ++id) {
        Vehicle vehicle{.systemId = id};
        world.wire->handler->received(vehicle.heartbeat(), id);
    }
    CHECK(world.wire->forgotten == std::vector<dh::Transport::Peer>{17});
    for (uint8_t id = 1; id <= 16; ++id) {
        CHECK(world.engine.send(commandTo(id)));
    }
    CHECK_FALSE(world.engine.send(commandTo(17)));
}

TEST_CASE("a listener that must be certain hears only the address of the vehicle, and nothing while there are two")
{
    ManyWorld world;
    Vehicle one, two;
    std::vector<char> certain, all;
    const auto keep = [](std::vector<char> &where) {
        return [&where](const mavlink_message_t &message, int) { where.push_back(mavlink_msg_statustext_get_severity(&message) + _MAV_PAYLOAD(&message)[1]); };
    };
    (void) world.engine.listen({.systemId = 1, .messageId = MAVLINK_MSG_ID_STATUSTEXT, .certain = true}, keep(certain));
    (void) world.engine.listen({.systemId = 1, .messageId = MAVLINK_MSG_ID_STATUSTEXT}, keep(all));
    const auto says = [&](Vehicle &vehicle, const char *text, dh::Transport::Peer from) { world.wire->handler->received(vehicle.text(text), from); };
    says(one, "a", 1);                                  // not known as a vehicle yet
    world.wire->handler->received(one.heartbeat(), 1);
    says(one, "b", 1);
    says(two, "c", 2);                                  // no heartbeat from there yet
    CHECK_FALSE(world.engine.vehicle(1)->twoAddresses);
    world.wire->handler->received(two.heartbeat(), 2);
    CHECK(world.engine.vehicle(1)->twoAddresses);
    says(one, "d", 1);
    says(two, "e", 2);
    world.pass(6s, [&]() { world.wire->handler->received(two.heartbeat(), 2); });
    CHECK_FALSE(world.engine.vehicle(1)->twoAddresses);
    says(one, "f", 1);
    says(two, "g", 2);
    CHECK(certain == std::vector<char>{'b', 'g'});
    CHECK(all == std::vector<char>{'a', 'b', 'c', 'd', 'e', 'f', 'g'});
}

namespace {
Bytes last(Wire &wire, dh::Transport::Peer to)
{
    const auto sent = wire.takeSent(to);
    REQUIRE_FALSE(sent.empty());
    REQUIRE(sent.back().msgid == MAVLINK_MSG_ID_HEARTBEAT);
    return Vehicle::bytes(sent.back());
}

/// The heartbeat of another ground station with the same program: only what is said here is not as in our own
Bytes twin(const dh::Engine &engine, uint8_t number, uint8_t component = 0, uint32_t mode = 0)
{
    mavlink_message_t message{};
    mavlink_heartbeat_t values{};
    values.type = MAV_TYPE_GCS;
    values.autopilot = MAV_AUTOPILOT_INVALID;
    values.system_status = MAV_STATE_ACTIVE;
    values.custom_mode = mode;
    mavlink_status_t status{};
    status.current_tx_seq = number;
    (void) mavlink_msg_heartbeat_encode_status(engine.config().systemId, component ? component : engine.config().componentId, &status, &message, &values);
    return Vehicle::bytes(message);
}
} // namespace

// PX4 with forwarding on two MAVLink channels sends what it gets on one out on the other, as it is (#201)

TEST_CASE("the own heartbeat that comes back on the other way is no other ground station: two addresses of one link")
{
    ManyWorld world;
    Vehicle vehicle;
    const auto speaks = [&]() {
        world.wire->handler->received(vehicle.heartbeat(), 1);
        world.wire->handler->received(vehicle.heartbeat(), 2);
    };
    speaks();
    // Each address has numbers of its own: what goes to 1 has another one than what goes to 2 at the same time
    (void) world.engine.send(commandTo(0));
    world.wire->handler->received(vehicle.heartbeat(), 3);
    for (int i = 0; i < 300; ++i) {                     // also when the number begins again
        world.pass(1s, speaks);
        world.wire->handler->received(last(*world.wire, 1), 2);
        world.wire->handler->received(last(*world.wire, 2), 1);
    }
    for (const auto &event : world.events) {
        CHECK_FALSE((event.kind == Kind::SameIdOnLink && event.systemId == 255));
    }

    // And another station is still found
    world.wire->handler->received(twin(world.engine, 200), 1);
    CHECK(world.events.back().kind == Kind::SameIdOnLink);
    CHECK(world.events.back().systemId == 255);
}

TEST_CASE("the own heartbeat that comes back on the other way is no other ground station: two links")
{
    World world;
    const auto [one, first] = world.link();
    const auto [two, second] = world.link();
    Vehicle vehicle;
    one->handler->received(vehicle.heartbeat());
    two->handler->received(vehicle.heartbeat());
    world.pass(1s);
    const Bytes onOne = last(*one, dh::Transport::kOnly);
    world.pass(3500ms);                                 // a slow way
    two->handler->received(onOne);
    CHECK(world.count(Kind::SameIdOnLink) == 0);

    world.pass(1s);
    const Bytes later = last(*one, dh::Transport::kOnly);
    one->breaks();                                      // what it has sent before may still come
    two->handler->received(later);
    CHECK(world.count(Kind::SameIdOnLink) == 0);
}

TEST_CASE("the own heartbeat that comes back is given to no listener")
{
    World world;
    const auto [one, first] = world.link();
    const auto [two, second] = world.link();
    Vehicle vehicle;
    one->handler->received(vehicle.heartbeat());
    two->handler->received(vehicle.heartbeat());
    int heard = 0;
    (void) world.engine.listen({}, [&](const mavlink_message_t &, int) { ++heard; });
    world.pass(1s);
    two->handler->received(last(*one, dh::Transport::kOnly));
    CHECK(heard == 0);
}

TEST_CASE("a heartbeat with the own ids that was not sent on another way just before is another ground station")
{
    World world;
    const auto [one, first] = world.link();
    const auto [two, second] = world.link();
    Vehicle vehicle;
    two->handler->received(vehicle.heartbeat());
    one->handler->received(vehicle.heartbeat());        // on both ways, or that alone would be the reason
    for (int i = 0; i < 50; ++i) {                      // so that the numbers of the two ways are far apart
        REQUIRE(world.engine.send(commandTo(1)));
    }
    world.pass(1s);
    const Bytes own = last(*one, dh::Transport::kOnly);
    const uint8_t number = own[4];
    REQUIRE(own == twin(world.engine, number));         // or the cases below would say nothing

    SUBCASE("another number") { two->handler->received(twin(world.engine, uint8_t(number + 100))); }
    SUBCASE("the next number, not sent yet") { two->handler->received(twin(world.engine, uint8_t(number + 1))); }
    SUBCASE("the same way: nothing sends back to where it came from") { one->handler->received(own); }
    SUBCASE("too long ago")
    {
        world.pass(5100ms);
        two->handler->received(own);
    }
    SUBCASE("too long ago, and nothing was sent since: the engine stood still")
    {
        world.now += 5100ms;
        two->handler->received(own);
    }
    SUBCASE("another program") { two->handler->received(twin(world.engine, number, 1)); }
    SUBCASE("other values") { two->handler->received(twin(world.engine, number, 0, 7)); }
    CHECK(world.count(Kind::SameIdOnLink) == 1);
}

// It counts as we do, once a second, so its number stays as far behind ours as it was when it began

TEST_CASE("another DroneHub with the own id is found at an address of its own, however close its number is to ours")
{
    for (int behind = 0; behind <= 5; ++behind) {
        CAPTURE(behind);
        SUBCASE("on the link of the vehicle")
        {
            ManyWorld world;
            Vehicle vehicle;
            world.pass(10s, [&]() { world.wire->handler->received(vehicle.heartbeat(), 1); });
            for (int i = 0; i < 10; ++i) {
                world.pass(1s, [&]() { world.wire->handler->received(vehicle.heartbeat(), 1); });
                const uint8_t ours = last(*world.wire, 1)[4];
                world.wire->handler->received(twin(world.engine, uint8_t(ours - behind)), 2);
            }
            CHECK(world.count(Kind::SameIdOnLink) == 1);
            CHECK(world.events.back().systemId == 255);
        }
        SUBCASE("on another link")
        {
            World world;
            const auto [one, first] = world.link();
            const auto [two, second] = world.link();
            Vehicle vehicle;
            world.pass(10s, [&, wire = one]() { wire->handler->received(vehicle.heartbeat()); });
            for (int i = 0; i < 10; ++i) {
                world.pass(1s, [&, wire = one]() { wire->handler->received(vehicle.heartbeat()); });
                const uint8_t ours = last(*one, dh::Transport::kOnly)[4];
                two->handler->received(twin(world.engine, uint8_t(ours - behind)));
            }
            CHECK(world.count(Kind::SameIdOnLink) == 1);
            CHECK(world.events.back().systemId == 255);
        }
    }
}

// The loss of each way (#155)

namespace {
/// Ten messages a second, the first of them a heartbeat; `gets` says whether the message with this place arrives
struct Channel
{
    Vehicle vehicle{};
    Wire &wire;
    dh::Transport::Peer from = dh::Transport::kOnly;
    std::function<bool(int)> gets = [](int) { return true; };
    int at = 0;

    void speaks()
    {
        const Bytes data = at % 10 == 0 ? vehicle.heartbeat() : vehicle.text("telemetry");
        if (gets(at++)) {
            wire.handler->received(data, from);
        }
    }
};

bool losesThreeOfTen(int at) { return at % 10 != 3 && at % 10 != 5 && at % 10 != 8; }

void fly(World &world, int seconds, std::initializer_list<Channel *> channels)
{
    for (int i = 0; i < seconds * 10; ++i) {
        for (Channel *const channel : channels) {
            channel->speaks();
        }
        world.pass(100ms);
    }
}

dh::Engine::Way wayOf(const World &world, int link, dh::Transport::Peer peer)
{
    const auto ways = world.engine.vehicle(1)->ways;
    const auto found = std::find_if(ways.begin(), ways.end(), [&](const auto &way) { return way.link == link && way.peer == peer; });
    REQUIRE(found != ways.end());
    return *found;
}
} // namespace

TEST_CASE("a vehicle with numbers of its own for each address loses nothing when nothing is lost")
{
    ManyWorld world;
    Channel a{.wire = *world.wire, .from = 1}, b{.wire = *world.wire, .from = 2};
    b.vehicle.status.current_tx_seq = 100;              // PX4 on two channels
    fly(world, 10, {&a, &b});
    CHECK(world.engine.vehicle(1)->messagesLost == 0);
    CHECK(world.engine.vehicle(1)->messagesReceived == 100);
    REQUIRE(world.engine.vehicle(1)->lossPercent);
    CHECK(*world.engine.vehicle(1)->lossPercent == doctest::Approx(0));

    b.gets = losesThreeOfTen;
    fly(world, 10, {&a, &b});
    CHECK(world.engine.vehicle(1)->ways.size() == 2);
    const auto one = wayOf(world, world.id, 1), two = wayOf(world, world.id, 2);
    CHECK(one.current);
    CHECK_FALSE(two.current);
    CHECK(one.messagesLost == 0);
    CHECK(one.messagesReceived == 200);
    CHECK(*one.lossPercent == doctest::Approx(0));
    CHECK(two.messagesLost == 30);
    CHECK(two.messagesReceived == 170);
    CHECK(*two.lossPercent == doctest::Approx(30).epsilon(0.1));
    CHECK(*world.engine.vehicle(1)->lossPercent == doctest::Approx(0));
}

TEST_CASE("the copy at the other address does not hide what one way loses")
{
    ManyWorld world;                                    // a router that sends the same on two ways
    Channel a{.wire = *world.wire, .from = 1, .gets = losesThreeOfTen}, b{.wire = *world.wire, .from = 2};
    fly(world, 10, {&a, &b});
    const auto vehicle = *world.engine.vehicle(1);
    CHECK(vehicle.messagesLost == 30);
    REQUIRE(vehicle.lossPercent);
    CHECK(*vehicle.lossPercent == doctest::Approx(30).epsilon(0.1));
    CHECK(wayOf(world, world.id, 1).messagesLost == 30);
    CHECK(wayOf(world, world.id, 2).messagesLost == 0);
    CHECK(wayOf(world, world.id, 2).messagesReceived == 100);
}

TEST_CASE("the loss of each of two links")
{
    World world;
    const auto [one, first] = world.link();
    const auto [two, second] = world.link();
    Channel a{.wire = *one}, b{.wire = *two, .gets = losesThreeOfTen};
    fly(world, 10, {&a, &b});
    CHECK(world.engine.vehicle(1)->ways.size() == 2);
    CHECK(wayOf(world, first, dh::Transport::kOnly).current);
    CHECK(wayOf(world, first, dh::Transport::kOnly).messagesLost == 0);
    CHECK_FALSE(wayOf(world, second, dh::Transport::kOnly).current);
    CHECK(wayOf(world, second, dh::Transport::kOnly).messagesLost == 30);
}

TEST_CASE("a way that was silent begins again, and the other one goes on")
{
    ManyWorld world;
    Channel a{.wire = *world.wire, .from = 1}, b{.wire = *world.wire, .from = 2};
    fly(world, 10, {&a, &b});
    b.gets = [](int) { return false; };
    fly(world, 4, {&a, &b});
    CHECK(wayOf(world, world.id, 2).silent);
    CHECK_FALSE(wayOf(world, world.id, 2).lossPercent);
    CHECK_FALSE(wayOf(world, world.id, 1).silent);
    REQUIRE(wayOf(world, world.id, 1).lossPercent);
    for (int i = 0; i < 5; ++i) {
        world.wire->handler->received(b.vehicle.text("no heartbeat yet"), 2);
    }
    CHECK(wayOf(world, world.id, 2).messagesReceived == 100);
    b.gets = [](int) { return true; };
    fly(world, 4, {&a, &b});
    CHECK_FALSE(wayOf(world, world.id, 2).silent);
    CHECK(wayOf(world, world.id, 2).messagesLost == 0); // nobody knows how many there were
    CHECK(wayOf(world, world.id, 2).messagesReceived == 140);
    CHECK(wayOf(world, world.id, 1).messagesLost == 0);
    CHECK(wayOf(world, world.id, 1).messagesReceived == 180);
}

TEST_CASE("a way where only the heartbeat gets lost still counts, and is not silent")
{
    ManyWorld world;
    Channel a{.wire = *world.wire, .from = 1}, b{.wire = *world.wire, .from = 2};
    fly(world, 10, {&a, &b});
    b.gets = [](int at) { return at % 10 != 0; };
    fly(world, 40, {&a, &b});                           // longer than an address without a heartbeat is remembered
    CHECK_FALSE(wayOf(world, world.id, 2).silent);
    CHECK(wayOf(world, world.id, 2).messagesReceived == 460);
    CHECK(wayOf(world, world.id, 2).messagesLost == 40);
    REQUIRE(wayOf(world, world.id, 2).lossPercent);
    CHECK(*wayOf(world, world.id, 2).lossPercent == doctest::Approx(10).epsilon(0.15));
    CHECK(wayOf(world, world.id, 1).messagesLost == 0);

    b.gets = [](int) { return false; };
    fly(world, 4, {&a, &b});
    CHECK(wayOf(world, world.id, 2).silent);
    fly(world, 30, {&a, &b});
    CHECK(world.engine.vehicle(1)->ways.size() == 1);
}

TEST_CASE("the counts are those of the way that is used, and stay while it is silent")
{
    ManyWorld world;
    Channel a{.wire = *world.wire, .from = 1, .gets = losesThreeOfTen}, b{.wire = *world.wire, .from = 2};
    fly(world, 10, {&a});
    CHECK(world.engine.vehicle(1)->messagesLost == 30);
    fly(world, 6, {&b});                                // it has moved
    CHECK(wayOf(world, world.id, 2).current);
    CHECK(world.engine.vehicle(1)->messagesLost == 0);
    CHECK(world.engine.vehicle(1)->messagesReceived == 60);
    fly(world, 31, {&b});
    CHECK(world.engine.vehicle(1)->ways.size() == 1);   // the old address is forgotten
    world.pass(60s);
    CHECK(world.engine.vehicle(1)->lost);
    REQUIRE(world.engine.vehicle(1)->ways.size() == 1);
    CHECK(world.engine.vehicle(1)->ways[0].silent);
    CHECK(world.engine.vehicle(1)->messagesReceived == 370);
}

TEST_CASE("who only uses the id of a vehicle at another address does not count as its loss")
{
    ManyWorld world;
    Channel a{.wire = *world.wire, .from = 1};
    Vehicle other;
    other.status.current_tx_seq = 60;
    for (int i = 0; i < 5; ++i) {
        fly(world, 1, {&a});
        world.wire->handler->received(other.text("no heartbeat from here"), 2);
    }
    CHECK(world.engine.vehicle(1)->messagesLost == 0);
    CHECK(world.engine.vehicle(1)->messagesReceived == 50);
    CHECK(world.engine.vehicle(1)->ways.size() == 1);
}

TEST_CASE("another vehicle at another address has ways and counts of its own")
{
    ManyWorld world;
    Channel a{.wire = *world.wire, .from = 1}, b{.vehicle = {.systemId = 2}, .wire = *world.wire, .from = 2, .gets = losesThreeOfTen};
    b.vehicle.status.current_tx_seq = 60;
    fly(world, 10, {&a, &b});
    REQUIRE(world.engine.vehicles().size() == 2);
    const auto one = *world.engine.vehicle(1), two = *world.engine.vehicle(2);
    REQUIRE(one.ways.size() == 1);
    REQUIRE(two.ways.size() == 1);
    CHECK(one.ways[0].peer == 1);
    CHECK(two.ways[0].peer == 2);
    CHECK(one.ways[0].current);
    CHECK(two.ways[0].current);
    CHECK(one.messagesReceived == 100);
    CHECK(one.messagesLost == 0);
    CHECK(two.messagesReceived == 70);
    CHECK(two.messagesLost == 30);
    CHECK_FALSE(one.twoAddresses);
    CHECK_FALSE(two.twoAddresses);
}

namespace {
/// One vehicle whose messages come to two addresses of the link, as over Wi-Fi and LTE to one port: 20 messages a second and a
/// heartbeat. The second way is 300 ms slower and loses every fourth message
struct TwoWaysToOnePort : ManyWorld
{
    Vehicle vehicle;
    std::deque<std::pair<dh::Engine::Time, Bytes>> slow;
    int said = 0;                   ///< by the vehicle
    int heard = 0;                  ///< by a listener of the engine
    int certain = 0;                ///< by one that wants to be sure whose message it is
    bool first = true, second = true;

    TwoWaysToOnePort()
    {
        (void) engine.listen({.systemId = 1, .messageId = MAVLINK_MSG_ID_STATUSTEXT}, [this](const mavlink_message_t &, int) { ++heard; });
        (void) engine.listen({.systemId = 1, .messageId = MAVLINK_MSG_ID_STATUSTEXT, .certain = true}, [this](const mavlink_message_t &, int) { ++certain; });
    }
    void say(const Bytes &data, int number)
    {
        if (first) {
            wire->handler->received(data, 1);
        }
        if (second && number % 4 != 0) {
            slow.push_back({now + 300ms, data});
        }
    }
    void run(std::chrono::milliseconds time)
    {
        for (auto passed = 0ms; passed < time; passed += 50ms) {
            now += 50ms;
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000ms == 0ms) {
                say(vehicle.heartbeat(), 1);
            }
            ++said;
            say(vehicle.text(std::to_string(said).c_str()), said);
            while (!slow.empty() && slow.front().first <= now) {
                wire->handler->received(slow.front().second, 2);
                slow.pop_front();
            }
            engine.tick();
        }
    }
};
} // namespace

TEST_CASE("one vehicle on two ways to one port is one vehicle: commands go to it, and nothing is heard twice (#155)")
{
    TwoWaysToOnePort world;
    world.run(3s);                                      // its heartbeat has to come on both ways, and 16 messages on the slower one
    world.said = world.heard = world.certain = 0;
    world.run(10s);
    CHECK(world.count(Kind::SameIdOnLink) == 0);
    CHECK(world.engine.vehicles().size() == 1);
    CHECK_FALSE(world.engine.vehicle(1)->twoAddresses);
    world.wire->sent.clear();
    const auto sent = world.engine.send(commandTo(1));
    CHECK_MESSAGE(sent, sent.text());
    CHECK(world.wire->takeSent(1).size() == 1);         // only on the way where it was heard first
    CHECK(world.wire->takeSent(2).empty());
    CHECK(world.heard == world.said);                   // each once
    CHECK(world.certain == world.said);                 // and it is sure whose they are

    SUBCASE("the first way is gone: the second one is used, and nobody takes it for a second vehicle") {
        world.first = false;
        const int before = world.heard, said = world.said;
        world.run(10s);
        CHECK(world.count(Kind::SameIdOnLink) == 0);
        CHECK(world.count(Kind::VehicleLost) == 0);
        world.wire->sent.clear();
        CHECK(world.engine.send(commandTo(1)));
        CHECK(world.wire->takeSent(2).size() == 1);
        CHECK(world.wire->takeSent(1).empty());
        // What this way does not lose, but for what is still on it at the end (300 ms)
        const int brought = (world.said - said) - (world.said - said) / 4;
        CHECK(world.heard - before <= brought);
        CHECK(world.heard - before >= brought - 6);
    }
    SUBCASE("the second way is gone: nothing changes") {
        world.second = false;
        world.run(10s);
        CHECK(world.count(Kind::SameIdOnLink) == 0);
        world.wire->sent.clear();
        CHECK(world.engine.send(commandTo(1)));
        CHECK(world.wire->takeSent(1).size() == 1);
        CHECK(world.heard == world.said);
    }
}

TEST_CASE("two vehicles with one id that say their own things are two, as before (#155)")
{
    ManyWorld world;
    Vehicle one, two;
    int said = 0;
    const auto run = [&](std::chrono::milliseconds time) {
        for (auto passed = 0ms; passed < time; passed += 50ms) {
            world.now += 50ms;
            if (std::chrono::duration_cast<std::chrono::milliseconds>(world.now.time_since_epoch()) % 1000ms == 0ms) {
                world.wire->handler->received(one.heartbeat(), 1);
                world.wire->handler->received(two.heartbeat(), 2);
            }
            ++said;
            // The same numbers, as two of a kind that were switched on together; what they say is their own
            world.wire->handler->received(one.text(("a" + std::to_string(said)).c_str()), 1);
            world.wire->handler->received(two.text(("b" + std::to_string(said)).c_str()), 2);
            world.engine.tick();
        }
    };
    run(10s);
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    const auto refused = world.engine.send(commandTo(1));
    CHECK(refused.why == dh::Engine::Sent::Why::SameId);
    run(30s);
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    CHECK(world.count(Kind::SameIdEnded) == 0);
    CHECK_FALSE(world.engine.send(commandTo(1)));
}

TEST_CASE("one vehicle on two ways, and then another one speaks at the second address: nothing is sent any more, and it is said (#155)")
{
    TwoWaysToOnePort world;
    world.run(10s);
    REQUIRE(world.engine.send(commandTo(1)));
    world.second = false;                               // the way is another vehicle's now
    world.slow.clear();
    Vehicle other;
    int said = 0;
    bool refusedSoon = false;
    for (int i = 0; i < 100; ++i) {                     // 5 s
        if (i % 20 == 0) {
            world.wire->handler->received(other.heartbeat(), 2);
        }
        world.wire->handler->received(other.text(("other " + std::to_string(++said)).c_str()), 2);
        world.run(50ms);
        if (i == 20) {
            refusedSoon = !world.engine.send(commandTo(1));
        }
    }
    CHECK(refusedSoon);                                 // after 1 s
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    CHECK(world.engine.send(commandTo(1)).why == dh::Engine::Sent::Why::SameId);
}

// Found in the review of #155 (b7): the answer to a command came first from the address that commands do not go to, and its
// copy from the right one was dropped as a copy, so nobody who waits for an answer heard it
TEST_CASE("the way that is not in use is the faster one, and only its heartbeats get lost: who wants to be sure hears all")
{
    ManyWorld world;
    Vehicle vehicle;
    std::deque<std::pair<dh::Engine::Time, Bytes>> slow;
    int said = 0, heard = 0, certain = 0;
    bool heartbeats = true;                             // on the second way
    (void) world.engine.listen({.systemId = 1, .messageId = MAVLINK_MSG_ID_STATUSTEXT}, [&](const mavlink_message_t &, int) { ++heard; });
    (void) world.engine.listen({.systemId = 1, .messageId = MAVLINK_MSG_ID_STATUSTEXT, .certain = true}, [&](const mavlink_message_t &, int) { ++certain; });
    world.wire->handler->received(vehicle.heartbeat(), 1);      // heard there first: commands go there
    const auto run = [&](std::chrono::milliseconds time) {
        for (auto passed = 0ms; passed < time; passed += 50ms) {
            world.now += 50ms;
            if (std::chrono::duration_cast<std::chrono::milliseconds>(world.now.time_since_epoch()) % 1000ms == 0ms) {
                const Bytes beat = vehicle.heartbeat();
                if (heartbeats) {
                    world.wire->handler->received(beat, 2);
                }
                slow.push_back({world.now + 300ms, beat});
            }
            const Bytes text = vehicle.text(std::to_string(++said).c_str());
            world.wire->handler->received(text, 2);
            slow.push_back({world.now + 300ms, text});
            while (!slow.empty() && slow.front().first <= world.now) {
                world.wire->handler->received(slow.front().second, 1);
                slow.pop_front();
            }
            world.engine.tick();
        }
    };
    run(6s);
    heartbeats = false;
    run(6s);                                            // now it is silent, but for its other messages
    said = heard = certain = 0;
    run(10s);
    CHECK(world.engine.send(commandTo(1)));             // the engine sends ...
    CHECK(heard >= said - 6);
    CHECK(heard <= said);                               // ... nobody hears a message twice ...
    CHECK(certain >= said - 6);                         // ... and it has to hear the answers
    CHECK(certain <= said);
}

// Found by sitl with two PX4 on one port, and shown without a simulator in the review of #277 (b7): half of what two vehicles
// say is the same, byte for byte, and that was enough to call them one
TEST_CASE("two vehicles with one id that were switched on together, and half of what they say is the same in both: they are two")
{
    ManyWorld world;
    Vehicle one, two;                                   // the same numbers in both
    int said = 0;
    bool sent = false;
    const auto run = [&](std::chrono::milliseconds time) {
        for (auto passed = 0ms; passed < time; passed += 50ms) {
            world.now += 50ms;
            if (std::chrono::duration_cast<std::chrono::milliseconds>(world.now.time_since_epoch()) % 1000ms == 0ms) {
                world.wire->handler->received(one.heartbeat(), 1);
                world.wire->handler->received(two.heartbeat(), 2);
            }
            ++said;
            // As SYS_STATUS or BATTERY_STATUS of two that stand still: no time in it. The others have their own
            const bool same = said % 2 == 0;
            world.wire->handler->received(one.text(((same ? "s" : "a") + std::to_string(said)).c_str()), 1);
            world.wire->handler->received(two.text(((same ? "s" : "b") + std::to_string(said)).c_str()), 2);
            world.engine.tick();
            sent = sent || (passed >= 5s && world.engine.send(commandTo(1)));
        }
    };
    run(30s);
    CHECK_FALSE(sent);
    CHECK(world.count(Kind::SameIdOnLink) == 1);
    CHECK(world.count(Kind::SameIdEnded) == 0);
}

TEST_CASE("two vehicles with one id: nearly all of what they say is the same, and one message in twenty is not. They are two")
{
    ManyWorld world;
    Vehicle one, two;
    int said = 0;
    bool sent = false;
    for (auto passed = 0ms; passed < 60s; passed += 50ms) {
        world.now += 50ms;
        if (std::chrono::duration_cast<std::chrono::milliseconds>(world.now.time_since_epoch()) % 1000ms == 0ms) {
            world.wire->handler->received(one.heartbeat(), 1);
            world.wire->handler->received(two.heartbeat(), 2);
        }
        const bool same = ++said % 20 != 0;
        world.wire->handler->received(one.text(((same ? "s" : "a") + std::to_string(said)).c_str()), 1);
        world.wire->handler->received(two.text(((same ? "s" : "b") + std::to_string(said)).c_str()), 2);
        world.engine.tick();
        sent = sent || (passed >= 5s && world.engine.send(commandTo(1)));
    }
    CHECK_FALSE(sent);
    CHECK(world.count(Kind::SameIdEnded) == 0);
}

TEST_CASE("one vehicle on two ways, and both lose messages: what one way has lost does not make two of it")
{
    ManyWorld world;
    Vehicle vehicle;
    std::deque<std::pair<dh::Engine::Time, Bytes>> slow;
    int said = 0, refused = 0;
    world.wire->handler->received(vehicle.heartbeat(), 1);
    for (auto passed = 0ms; passed < 60s; passed += 50ms) {
        world.now += 50ms;
        if (std::chrono::duration_cast<std::chrono::milliseconds>(world.now.time_since_epoch()) % 1000ms == 0ms) {
            const Bytes beat = vehicle.heartbeat();
            world.wire->handler->received(beat, 2);
            slow.push_back({world.now + 300ms, beat});
        }
        const Bytes text = vehicle.text(std::to_string(++said).c_str());
        if (said % 5 != 0) {
            world.wire->handler->received(text, 2);     // the faster way loses every fifth ...
        }
        if (said % 7 != 0) {
            slow.push_back({world.now + 300ms, text});  // ... and the slower one every seventh
        }
        while (!slow.empty() && slow.front().first <= world.now) {
            world.wire->handler->received(slow.front().second, 1);
            slow.pop_front();
        }
        world.engine.tick();
        refused += passed >= 15s && !world.engine.send(commandTo(1));
    }
    CHECK(refused == 0);
}

// Found in the review of #277 (b7): what differed before the first message that was the same was compared with nothing
TEST_CASE("two vehicles, their numbers fall together, first they say their own things and then 10 messages that are the same")
{
    for (int own = 20; own <= 60; own += 10) {
        CAPTURE(own);
        ManyWorld world;
        Vehicle one, two;
        int said = 0, sent = 0;
        for (auto passed = 0ms; passed < 60s; passed += 50ms) {
            world.now += 50ms;
            if (passed % 1000ms == 0ms) {
                world.wire->handler->received(one.heartbeat(), 1);
                world.wire->handler->received(two.heartbeat(), 2);
            }
            const bool same = said % (own + 10) >= own;
            ++said;
            world.wire->handler->received(one.text(((same ? "s" : "a") + std::to_string(said)).c_str()), 1);
            world.wire->handler->received(two.text(((same ? "s" : "b") + std::to_string(said)).c_str()), 2);
            world.engine.tick();
            if (world.engine.send(commandTo(1)) && passed > 500ms) {
                ++sent;
            }
        }
        CHECK(sent == 0);
    }
}

// Found by sitl with ArduCopter (about 100 messages a second: its numbers go round in 2.2 to 2.5 s, less than kCopyWithin), and shown
// without a simulator in the review of #277 (b7): the unchanged SYS_STATUS of the round before was taken for the copy
TEST_CASE("one vehicle, two ways, 100 messages a second: a message that is the same after 256 others is no copy")
{
    for (const auto late : {0ms, 20ms, 300ms, 900ms}) {
        CAPTURE(late.count());
        ManyWorld world;
        Vehicle vehicle;
        std::deque<std::pair<dh::Engine::Time, Bytes>> slow;
        int said = 0, refused = 0, asked = 0, heard = 0, counted = 0;
        (void) world.engine.listen({.systemId = 1, .messageId = MAVLINK_MSG_ID_STATUSTEXT, .certain = true}, [&](const mavlink_message_t &, int) { ++heard; });
        for (auto passed = 0ms; passed < 60s; passed += 10ms) {
            world.now += 10ms;
            Bytes data;
            if (said % 100 == 0) {
                data = vehicle.heartbeat();
            } else {        // 256 messages make a round: what has the same place in it says the same, for one of ten
                const int place = said % 256;
                data = vehicle.text((place % 10 == 5 ? "s" + std::to_string(place) : "a" + std::to_string(said)).c_str());
                counted += passed > 5s;
            }
            ++said;
            if (passed <= 5s) {
                heard = 0;
            }
            world.wire->handler->received(data, 1);
            slow.push_back({world.now + late, data});
            while (!slow.empty() && slow.front().first <= world.now) {
                world.wire->handler->received(slow.front().second, 2);
                slow.pop_front();
            }
            world.engine.tick();
            if (passed > 5s) {
                ++asked;
                refused += !world.engine.send(commandTo(1));
            }
        }
        CHECK(asked > 0);
        CHECK(refused == 0);
        CHECK(heard >= counted * 99 / 100);             // who wants to be sure whose message it is
        CHECK(heard <= counted);
        CHECK(world.count(Kind::SameIdOnLink) == 0);
    }
}

// Found by sitl with ArduCopter (link-two-addresses 4/6), and shown without a simulator in the review of #277 (b7): half a round
// was counted from the end of the list of the other address, and that list grows old when its way is silent
namespace {
struct BothSilent
{
    int sent = 0;
    int refused = 0;
    int told = 0;       ///< SameIdOnLink
};

/// 100 messages a second for a minute, every tenth the same in the next round of the numbers. Both ways are cut after 20 s, for `silent`
BothSilent bothSilent(bool two, std::chrono::milliseconds silent, std::chrono::milliseconds late)
{
    ManyWorld world;
    Vehicle a, b;
    std::deque<std::pair<dh::Engine::Time, Bytes>> slow;
    BothSilent result;
    int said = 0;
    for (auto passed = 0ms; passed < 60s; passed += 10ms, ++said) {
        world.now += 10ms;
        Bytes first, second;
        if (said % 100 == 0) {
            first = a.heartbeat();
            second = b.heartbeat();
        } else {
            const int place = said % 256;
            const bool same = place % 10 == 5;          // two of one kind say this one alike, too
            const std::string what = same ? "s" + std::to_string(place) : std::to_string(said);
            first = a.text((same ? what : "a" + what).c_str());
            second = b.text((same ? what : "b" + what).c_str());
        }
        if (passed < 20s || passed >= 20s + silent) {
            world.wire->handler->received(first, 1);
            slow.push_back({world.now + late, two ? second : first});
        }
        while (!slow.empty() && slow.front().first <= world.now) {
            world.wire->handler->received(slow.front().second, 2);
            slow.pop_front();
        }
        world.engine.tick();
        if (passed > 5s) {
            ++(world.engine.send(commandTo(1)) ? result.sent : result.refused);
        }
    }
    result.told = world.count(Kind::SameIdOnLink);
    return result;
}
}

// Found in the review of #277: half a round was counted by the messages that came. What both ways lost was not counted, so a message
// of the round before was taken for the copy, and the vehicle for two: nothing was sent for 38 s after both ways were back
// Found in the review of #302: almost a whole round lost (2.4 to 2.56 s) was taken for a few numbers back, with the same end
TEST_CASE("one vehicle, two ways, 100 messages a second: both are silent for a while and come back")
{
    for (const auto &[silent, late] : {std::pair(1000ms, 300ms), std::pair(1500ms, 0ms), std::pair(2300ms, 0ms), std::pair(2300ms, 300ms),
                                        std::pair(2400ms, 0ms), std::pair(2400ms, 300ms), std::pair(2450ms, 0ms), std::pair(2450ms, 300ms),
                                        std::pair(2500ms, 0ms), std::pair(2500ms, 300ms)}) {
        const BothSilent result = bothSilent(false, silent, late);
        CAPTURE(silent.count());
        CAPTURE(late.count());
        CHECK(result.refused <= 150);           // 1.5 s, when both ways are there again
        CHECK(result.told == 0);
    }
}

TEST_CASE("two vehicles with one id, 100 messages a second: both are silent for a while and come back, and nothing is sent")
{
    for (const auto &[silent, late] : {std::pair(1000ms, 300ms), std::pair(1500ms, 0ms), std::pair(2300ms, 0ms), std::pair(2300ms, 300ms),
                                        std::pair(2400ms, 0ms), std::pair(2400ms, 300ms), std::pair(2450ms, 0ms), std::pair(2450ms, 300ms),
                                        std::pair(2500ms, 0ms), std::pair(2500ms, 300ms)}) {
        const BothSilent result = bothSilent(true, silent, late);
        CAPTURE(silent.count());
        CAPTURE(late.count());
        CHECK(result.sent == 0);
        CHECK(result.told > 0);
    }
}

TEST_CASE("one vehicle, two ways, 100 messages a second: one of them is silent for a while and comes back")
{
    // b7's test had 36 cases of 80 s (3 delays, 6 silences): with ASan that took about 18 minutes on a Mac, and all of them
    // passed with the fix. These 12 are kept: both ways, without and with a delay, and a silence shorter than a round of the
    // numbers (2.56 s), a little longer, and much longer
    for (const auto late : {0ms, 300ms}) for (const int which : {1, 2}) for (const auto silent : {1s, 3s, 12s}) {
        ManyWorld world;
        Vehicle vehicle;
        std::deque<std::pair<dh::Engine::Time, Bytes>> slow;
        int said = 0, refused = 0;
        for (auto passed = 0ms; passed < 60s; passed += 10ms) {
            world.now += 10ms;
            Bytes data;
            if (said % 100 == 0) {
                data = vehicle.heartbeat();
            } else {
                const int place = said % 256;
                data = vehicle.text((place % 10 == 5 ? "s" + std::to_string(place) : "a" + std::to_string(said)).c_str());
            }
            ++said;
            const bool cut = passed >= 20s && passed < 20s + silent;
            if (!(cut && which == 1)) world.wire->handler->received(data, 1);
            if (!(cut && which == 2)) slow.push_back({world.now + late, data});
            while (!slow.empty() && slow.front().first <= world.now) {
                world.wire->handler->received(slow.front().second, 2);
                slow.pop_front();
            }
            world.engine.tick();
            if (passed > 5s) refused += !world.engine.send(commandTo(1));
        }
        CAPTURE(which);
        CAPTURE(silent.count());
        CAPTURE(late.count());
        CHECK(refused <= 50);               // half a second, when the way is there again
        CHECK(world.count(Kind::SameIdOnLink) == 0);
    }
}

namespace {
/// Two vehicles with one id at two addresses, 100 messages a second each, the heartbeats `offset` apart. Every 10 ms a command is tried
struct TwoSilent
{
    ManyWorld world;
    Vehicle a, b;
    int offset = 0, said = 0;
    size_t toFirst = 0, toSecond = 0;           ///< what has gone out on the wire, but for the heartbeats
    int taken = 0;                              ///< by send()

    void step(bool first, bool second)
    {
        world.now += 10ms;
        const Bytes one = said % 100 == 0 ? a.heartbeat() : a.text(("a" + std::to_string(said)).c_str());
        const Bytes two = said % 100 == offset ? b.heartbeat() : b.text(("b" + std::to_string(said)).c_str());
        ++said;
        if (first) world.wire->handler->received(one, 1);
        if (second) world.wire->handler->received(two, 2);
        world.engine.tick();
        taken += bool(world.engine.send(commandTo(1)));
        const auto commands = [&](dh::Transport::Peer peer) {
            size_t count = 0;
            for (const mavlink_message_t &message : world.wire->takeSent(peer)) count += message.msgid == MAVLINK_MSG_ID_COMMAND_LONG;
            return count;
        };
        toFirst += commands(1);
        toSecond += commands(2);
    }
    void run(std::chrono::milliseconds time, bool first, bool second)
    {
        for (auto passed = 0ms; passed < time; passed += 10ms) step(first, second);
    }
    /// Both are there for 20 s, and it is known that they are two
    void begin(int apart)
    {
        offset = apart;
        run(20s, true, true);
        REQUIRE(world.count(Kind::SameIdOnLink) == 1);
        taken = 0;
        toFirst = toSecond = 0;
    }
};
}

// #304: 5 s after both had fallen silent the engine forgot that they were two, and every command went to the one that was heard last
TEST_CASE("two vehicles with one id: both are silent for longer than 5 s and come back: nothing is sent, on the wire too")
{
    for (const auto silent : {4500ms, 6000ms, 8000ms, 15000ms, 40000ms}) for (const int offset : {0, 50}) {
        CAPTURE(silent.count());
        CAPTURE(offset);
        TwoSilent two;
        two.begin(offset);
        two.run(silent, false, false);
        CHECK(two.taken == 0);
        two.run(20s, true, true);
        CHECK(two.taken == 0);
        CHECK(two.toFirst + two.toSecond == 0);
        CHECK(two.world.count(Kind::SameIdOnLink) == 1);
        CHECK(two.world.count(Kind::SameIdEnded) == 0);
    }
}

TEST_CASE("two vehicles with one id: both are silent, and only one comes back: it gets commands when it was alone for 5 s")
{
    for (const auto silent : {6000ms, 8000ms, 40000ms}) {
        CAPTURE(silent.count());
        TwoSilent two;
        two.begin(50);
        two.run(silent, false, false);
        two.run(4s, false, true);
        CHECK(two.taken == 0);
        two.run(8s, false, true);
        CHECK(two.taken > 500);
        CHECK(two.toFirst == 0);
        CHECK(two.toSecond == size_t(two.taken));
        CHECK(two.world.count(Kind::SameIdEnded) == 1);
    }
}

TEST_CASE("two vehicles with one id: one of them goes for good: the other one gets commands after 5 s, as before")
{
    TwoSilent two;
    two.begin(50);
    two.run(4s, true, false);
    CHECK(two.taken == 0);
    two.run(3s, true, false);
    CHECK(two.taken > 150);
    CHECK(two.toFirst == size_t(two.taken));
    CHECK(two.toSecond == 0);
}

TEST_CASE("two vehicles with one id on a link that falls silent, and one of them is heard on another link: it gets commands there")
{
    TwoSilent two;
    const auto [other, id] = two.world.link();
    two.begin(50);
    for (int i = 0; i < 1200; ++i) {
        if (i % 100 == 0) other->handler->received(two.a.heartbeat());
        two.step(false, false);
    }
    CHECK(two.taken > 400);
    CHECK(two.toFirst + two.toSecond == 0);
    CHECK(other->takeSent().size() >= size_t(two.taken));
}
