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

TEST_CASE("two vehicles with one id: also over when both are silent, or when their link is removed")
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
        CHECK(world.engine.send(commandTo(1)));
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
