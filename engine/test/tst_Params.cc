#include <doctest.h>

#include "FakeParams.h"

using namespace fake;
using State = dh::Params::State;

namespace {
constexpr uint8_t kArduPilot = MAV_AUTOPILOT_ARDUPILOTMEGA, kPx4 = MAV_AUTOPILOT_PX4;
constexpr uint8_t kFloat = MAV_PARAM_TYPE_REAL32;

/// Loses the first transmission of the parameters for which `which` holds, not what is asked for again
auto losesFirst(std::function<bool(int index)> which)
{
    return [which, seen = std::set<int>()](const mavlink_message_t &message) mutable {
        if (message.msgid != MAVLINK_MSG_ID_PARAM_VALUE) {
            return 1;
        }
        const int index = mavlink_msg_param_value_get_param_index(&message);
        return which(index) && seen.insert(index).second ? 0 : 1;
    };
}

std::vector<ParamVehicle::Entry> added(int count)
{
    std::vector<ParamVehicle::Entry> entries;
    for (int i = 0; i < count; ++i) {
        entries.push_back({"NEW" + std::to_string(i), kFloat, std::bit_cast<uint32_t>(7.f)});
    }
    return entries;
}
} // namespace

TEST_CASE("the whole list: every parameter once, with its type and value")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamVehicle vehicle(autopilot, 950);
        vehicle.table[3] = {"WHOLE", MAV_PARAM_TYPE_INT32, autopilot == kPx4 ? uint32_t(-1062731519) : std::bit_cast<uint32_t>(-12.f)};
        ParamWorld world(vehicle);
        CHECK(world.status().state == State::None);
        world.run(3s);
        CHECK(world.vehicle.lists == 0);                // nothing is asked for by itself
        world.params.load(1);
        CHECK(world.status().state == State::Loading);
        const auto status = world.load();
        CHECK(status.state == State::Complete);
        CHECK(status.known == 950);
        CHECK(status.count == 950);
        CHECK(status.missing.empty());
        CHECK(world.right());
        CHECK(world.vehicle.reads.empty());             // nothing was missing, so nothing is asked for again
        world.run(20s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.vehicle.reads.empty());
    }
}

TEST_CASE("a name of 16 characters has no zero at its end")
{
    ParamVehicle vehicle(kPx4, 2);
    vehicle.table.push_back({"ABCDEFGHIJKLMNOP", kFloat, 0});
    ParamWorld world(vehicle);
    CHECK(world.load().state == State::Complete);
    CHECK(world.params.list(1).contains("ABCDEFGHIJKLMNOP"));
    CHECK(world.right());
}

TEST_CASE("the request for the list is lost: again after 3 s, and not for ever")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    int sent = 0;
    world.toVehicle = [&](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST && ++sent <= 3 ? 0 : 1; };
    CHECK(world.load().state == State::Complete);
    CHECK(sent == 4);
    CHECK(world.right());

    sent = 0;
    world.toVehicle = [&](const auto &message) { sent += message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST; return 0; };
    const auto status = world.load();
    CHECK(status.state == State::Incomplete);
    CHECK_FALSE(status.why.empty());
    CHECK(sent == 4);
    world.run(30s);
    CHECK(sent == 4);
}

TEST_CASE("the request for the list is lost, and PX4 sends a value that has changed: that is no list")
{
    ParamWorld world(ParamVehicle(kPx4, 900));
    int sent = 0;
    world.toVehicle = [&](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST && ++sent == 1 ? 0 : 1; };
    world.meanwhile = [&, step = 0]() mutable {
        if (++step == 5) {                              // with its real index, as PX4 does
            world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[899], 899, 900)));
        }
    };
    CHECK(world.load().state == State::Complete);
    CHECK(world.right());
    CHECK(sent == 2);
    CHECK(world.vehicle.reads.empty());
}

TEST_CASE("only what is missing is asked for again")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 500));
        world.toApp = losesFirst([](int index) { return index % 10 == 4; });
        CHECK(world.load().state == State::Complete);
        CHECK(world.right());
        CHECK(world.vehicle.lists == 1);
        CHECK(std::set<int>(world.vehicle.reads.begin(), world.vehicle.reads.end()).size() == 50);
        CHECK(world.vehicle.reads.size() == 50);
        CHECK(std::all_of(world.vehicle.reads.begin(), world.vehicle.reads.end(), [](int index) { return index % 10 == 4; }));
    }
}

TEST_CASE("many are missing: never more requests than ArduPilot has room for")
{
    ParamWorld world(ParamVehicle(kArduPilot, 400));
    world.toApp = losesFirst([](int index) { return index >= 50 && index < 350; });
    CHECK(world.load().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.dropped == 0);
    CHECK(world.mostAtOnce <= 10);
    CHECK(world.vehicle.reads.size() == 300);
}

TEST_CASE("ArduPilot says how many there are only when asked after the list: without an answer it is not called complete")
{
    ParamWorld world(ParamVehicle(kArduPilot, 200));
    world.toVehicle = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ ? 0 : 1; };
    const auto status = world.load();
    CHECK(status.state == State::Incomplete);
    CHECK(status.known == 200);
    CHECK(status.missing.empty());
    CHECK_FALSE(status.why.empty());
}

TEST_CASE("the last ones are missing: the end of the list shows by its silence")
{
    ParamWorld world(ParamVehicle(kPx4, 300));
    world.toApp = losesFirst([](int index) { return index >= 280 && index < 65535; });
    CHECK(world.load().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("one never comes: said so, all others are there")
{
    ParamWorld world(ParamVehicle(kArduPilot, 200));
    world.toApp = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "P0077" ? 0 : 1; };
    const auto status = world.load();
    CHECK(status.state == State::Incomplete);
    CHECK(status.known == 199);
    CHECK(status.count == 200);
    CHECK(status.missing == std::vector<uint16_t>{77});
    CHECK_FALSE(status.why.empty());
    CHECK(world.vehicle.reads == std::vector<int>(5, 77));
    CHECK(world.params.list(1).size() == 199);
    world.run(30s);
    CHECK(world.vehicle.reads.size() == 5);
}

TEST_CASE("the vehicle falls silent after the list, but its heartbeat goes on: it ends all the same")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.toApp = losesFirst([](int index) { return index % 2 == 0; });
    world.toVehicle = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ ? 0 : 1; };
    const auto status = world.load(15s);
    CHECK(status.state == State::Incomplete);
    CHECK(status.missing.size() == 500);
}

TEST_CASE("the vehicle falls silent when the missing ones are asked for: hundreds of them do not take minutes")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.toApp = losesFirst([](int index) { return index % 2 == 0; });
    world.toVehicle = [](const auto &message) {
        return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ && mavlink_msg_param_request_read_get_param_index(&message) >= 0 ? 0 : 1;
    };
    const auto status = world.load(15s);
    CHECK(status.state == State::Incomplete);
    CHECK(status.missing.size() == 500);
}

TEST_CASE("twice and in another order: the same list")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 350));
        world.toApp = [n = 0](const auto &) mutable { return ++n % 3 == 0 ? 2 : 1; };
        world.toVehicle = [](const auto &) { return 2; };
        world.order = [](auto &messages) { std::reverse(messages.begin(), messages.end()); };
        const auto status = world.load();
        CHECK(status.state == State::Complete);
        CHECK(status.known == 350);
        CHECK(world.right());
    }
}

TEST_CASE("parameters appear before the place that the list has reached: not complete without them")
{
    // Measured with BTN_ENABLE on ArduCopter: every index comes, the last ones with parameters that are there already
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 600));
        bool done = false;
        world.meanwhile = [&]() {
            if (!done && world.vehicle.reached() >= 300) {
                done = true;
                world.vehicle.insert(100, added(13));
            }
        };
        const auto status = world.load();
        REQUIRE(done);
        CHECK(status.state == State::Complete);
        CHECK(status.known == 613);
        CHECK(world.right());
        CHECK(world.vehicle.lists == 2);
    }
}

TEST_CASE("ArduPilot confirms the switch that makes parameters appear: their places are not asked for one by one")
{
    ParamWorld world(ParamVehicle(kArduPilot, 600));
    bool done = false;
    world.meanwhile = [&]() {
        if (!done && world.vehicle.reached() >= 300) {
            done = true;
            world.vehicle.insert(100, added(13));
            world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[99], 65535, 613)));
        }
        if (world.vehicle.reached() == 613 && world.vehicle.lists == 1) {          // and again, after the last of the list
            world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[99], 65535, 613)));
        }
    };
    CHECK(world.load().state == State::Complete);
    REQUIRE(done);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 2);
    CHECK(world.vehicle.reads.empty());
}

TEST_CASE("parameters appear behind the place that the list has reached")
{
    ParamWorld world(ParamVehicle(kArduPilot, 600));
    bool done = false;
    world.meanwhile = [&]() {
        if (!done && world.vehicle.reached() >= 300) {
            done = true;
            world.vehicle.insert(500, added(13));
        }
    };
    CHECK(world.load().state == State::Complete);
    REQUIRE(done);
    CHECK(world.right());
}

TEST_CASE("a late message of the list is no answer to the question how many there are now")
{
    ParamWorld world(ParamVehicle(kArduPilot, 300));
    bool grown = false;
    int answers = 0;
    world.meanwhile = [&]() {
        if (!grown && world.vehicle.reached() == 200) {         // behind the place that the list has reached
            grown = true;
            world.vehicle.insert(10, {{"NEW_ONE", MAV_PARAM_TYPE_REAL32, 0}, {"NEW_TWO", MAV_PARAM_TYPE_REAL32, 0}});
        }
        if (!world.vehicle.names.empty() && answers == 0) {     // P0000 from the list, once more, with the number from before
            world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[0], 0, 300)));
        }
    };
    world.toApp = [&](const auto &message) {                    // the first answer is late
        return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && !world.vehicle.names.empty()
            && mavlink_msg_param_value_get_param_index(&message) == 65535 && ++answers == 1 ? 0 : 1;
    };
    CHECK(world.load().state == State::Complete);
    CHECK(grown);
    CHECK(world.right());
}

TEST_CASE("names without end: they do not fill the memory, and that is no complete list")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1500));
    int n = 0;
    world.meanwhile = [&]() {
        for (int i = 0; i < 4000 && world.status().state == State::Loading; ++i) {
            world.wire->handler->received(Vehicle::bytes(world.vehicle.value({"X" + std::to_string(++n), MAV_PARAM_TYPE_REAL32, 0}, 65535, 1500)));
        }
    };
    const auto status = world.load();
    CHECK(status.state == State::Incomplete);
    CHECK_FALSE(status.why.empty());
    CHECK(status.known <= 10000);
    CHECK(world.params.list(1).size() <= 10000);
    CHECK(status.lists == 1);
}

TEST_CASE("parameters are gone at the next load: they do not stay in the list")
{
    ParamWorld world(ParamVehicle(kArduPilot, 100));
    CHECK(world.load().state == State::Complete);
    world.vehicle.table.erase(world.vehicle.table.begin() + 10, world.vehicle.table.begin() + 20);
    CHECK(world.load().state == State::Complete);
    CHECK(world.params.list(1).size() == 90);
    CHECK(world.right());
}

TEST_CASE("the old list stays until the new one has ended")
{
    ParamWorld world(ParamVehicle(kArduPilot, 500));
    CHECK(world.load().state == State::Complete);
    world.params.load(1);
    world.run(200ms);
    CHECK(world.status().state == State::Loading);
    CHECK(world.status().known < 500);
    CHECK(world.params.list(1).size() == 500);
}

TEST_CASE("parameters that keep appearing: it ends, and is not called complete")
{
    ParamWorld world(ParamVehicle(kArduPilot, 600));
    int list = 0;
    world.meanwhile = [&]() {
        if (world.vehicle.lists > list && world.vehicle.reached() >= 300) {
            list = world.vehicle.lists;
            world.vehicle.insert(10, {{"NEW" + std::to_string(list), kFloat, 0}});
        }
    };
    const auto status = world.load();
    CHECK(status.state == State::Incomplete);
    CHECK_FALSE(status.why.empty());
    CHECK(world.vehicle.lists == 3);
}

TEST_CASE("the hash of PX4 is no parameter, and shows that a value has changed unseen")
{
    ParamWorld world(ParamVehicle(kPx4, 400));
    auto status = world.load();
    CHECK(status.state == State::Complete);
    CHECK(status.hash == 1000);
    CHECK_FALSE(world.params.list(1).contains("_HASH_CHECK"));
    CHECK(world.vehicle.lists == 1);
    CHECK(world.right());

    bool done = false;
    world.meanwhile = [&]() {
        if (!done && world.vehicle.lists == 2 && world.vehicle.reached() >= 300 && world.vehicle.reached() < 400) {
            done = true;                                // what PX4 says about it is lost
            world.vehicle.table[5].bits = std::bit_cast<uint32_t>(99.f);
            world.vehicle.hash = 2000;
        }
    };
    status = world.load();
    REQUIRE(done);
    CHECK(status.state == State::Complete);
    CHECK(status.hash == 2000);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 3);
}

TEST_CASE("without a hash at the start, or without one at the end, the list is complete all the same")
{
    for (const bool start : {true, false}) {
        CAPTURE(start);
        ParamWorld world(ParamVehicle(kPx4, 100));
        world.toApp = [start, n = 0](const auto &message) mutable {
            return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "_HASH_CHECK" && (++n == 1) == start ? 0 : 1;
        };
        CHECK(world.load().state == State::Complete);
        CHECK(world.right());
        CHECK_FALSE(world.params.list(1).contains("_HASH_CHECK"));
    }
}

TEST_CASE("the parameters of a camera on the vehicle are not those of the autopilot")
{
    ParamWorld world(ParamVehicle(kArduPilot, 200));
    world.meanwhile = [&]() {
        const auto message = world.vehicle.value({"CAM_MODE", kFloat, 0}, 3, 9, MAV_COMP_ID_CAMERA);
        world.wire->handler->received(Vehicle::bytes(message));
    };
    const auto status = world.load();
    CHECK(status.state == State::Complete);
    CHECK(status.count == 200);
    CHECK(world.right());
}

TEST_CASE("ArduPilot sends values without an index meanwhile: they do not stand for a missing one")
{
    ParamWorld world(ParamVehicle(kArduPilot, 300));
    world.toApp = losesFirst([](int index) { return index == 250; });
    world.meanwhile = [&]() {
        world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[7], 65535, 300)));
    };
    CHECK(world.load().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.reads == std::vector<int>{250});
}

TEST_CASE("an autopilot whose encoding is not known: no numbers that may be nonsense")
{
    ParamWorld world(ParamVehicle(MAV_AUTOPILOT_GENERIC, 20));
    const auto status = world.load();
    CHECK(status.state == State::Incomplete);
    CHECK_FALSE(status.why.empty());
    CHECK(world.params.list(1).empty());

    mavlink_autopilot_version_t values{};
    values.capabilities = MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_C_CAST;
    mavlink_message_t message{};
    (void) mavlink_msg_autopilot_version_encode_status(1, 1, &world.vehicle.status, &message, &values);
    world.wire->handler->received(Vehicle::bytes(message));
    CHECK(world.load().state == State::Complete);
    CHECK(world.params.list(1).size() == 20);
}

TEST_CASE("what one autopilot has said of its encoding does not hold for another one with its id")
{
    ParamWorld world(ParamVehicle(kPx4, 50));
    mavlink_autopilot_version_t values{};
    values.capabilities = MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_BYTEWISE;
    mavlink_message_t message{};
    (void) mavlink_msg_autopilot_version_encode_status(1, 1, &world.vehicle.status, &message, &values);
    world.wire->handler->received(Vehicle::bytes(message));
    CHECK(world.load().state == State::Complete);
    world.vehicle = ParamVehicle(kArduPilot, 60);
    world.run(2s);
    CHECK(world.load().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("no such vehicle, a vehicle that is lost, and one that gets lost meanwhile")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.params.load(9);
    world.params.tick();
    CHECK(world.params.status(9).state == State::Incomplete);
    CHECK_FALSE(world.params.status(9).why.empty());

    world.params.load(1);
    world.run(300ms);
    CHECK(world.status().state == State::Loading);
    world.beats = false;
    world.toApp = [](const auto &) { return 0; };
    world.run(5s);
    CHECK(world.status().state == State::Incomplete);
    CHECK(world.status().why.find("lost") != std::string::npos);
    const auto asked = world.vehicle.reads.size();
    world.run(10s);
    CHECK(world.vehicle.reads.size() == asked);
    CHECK(world.load().state == State::Incomplete);     // still lost
}

namespace {
/// The vehicle is gone for 5 s, and `next` comes in its place
void replace(ParamWorld &world, ParamVehicle next)
{
    world.beats = false;
    world.vehicle.answers = false;
    world.run(5s);
    REQUIRE(world.engine.vehicle(1)->lost);
    world.vehicle = std::move(next);
    world.beats = true;
    world.beat = 0;
}

ParamVehicle other(uint8_t autopilot, int count)
{
    ParamVehicle vehicle(autopilot, count);
    vehicle.uid2 = 8;
    for (auto &entry : vehicle.table) {
        entry.bits = std::bit_cast<uint32_t>(-1.f);
    }
    return vehicle;
}

/// It sends one by itself, as after a write of another ground station
void says(ParamWorld &world, size_t index)
{
    world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[index], 65535, uint16_t(world.vehicle.table.size()))));
}
} // namespace

TEST_CASE("another vehicle comes with the id of the one that is gone: nothing is mixed, and its own list is read")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool old : {false, true}) {          // the field in which the hardware has its number
            CAPTURE(int(autopilot));
            CAPTURE(old);
            ParamWorld world(ParamVehicle(autopilot, 50));
            world.vehicle.uid2 = old ? 0 : 7;
            world.vehicle.uid = 100;
            CHECK(world.load().state == State::Complete);
            auto next = other(autopilot, 40);
            next.uid2 = old ? 0 : 8;
            next.uid = old ? 101 : 100;
            replace(world, std::move(next));
            world.wire->handler->received(world.vehicle.heartbeat());
            says(world, 3);
            bool outdated = false, mixed = false;
            for (int i = 0; i < 100; ++i) {
                const auto list = world.params.list(1);
                const auto foreign = std::count_if(list.begin(), list.end(), [](const auto &one) { return one.second.value.value == std::variant<int64_t, float>(-1.f); });
                mixed = mixed || (foreign != 0 && size_t(foreign) != list.size());
                world.step();
                outdated = outdated || world.status().state == State::Outdated;
                CHECK((world.status().state != State::Complete || world.right()));
            }
            CHECK_FALSE(mixed);
            CHECK(outdated);
            CHECK(world.status().state == State::Complete);
            CHECK(world.right());
            CHECK(world.vehicle.lists == 1);
        }
    }
}

TEST_CASE("the same vehicle comes back: its list is read once more, because what has changed meanwhile was not heard")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        CHECK(world.load().state == State::Complete);
        auto same = world.vehicle;
        same.answers = true;
        same.table[3].bits = std::bit_cast<uint32_t>(77.f);
        replace(world, same);
        world.toApp = [n = 0](const auto &message) mutable { return message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION && ++n == 1 ? 0 : 1; };
        bool wrong = false;
        world.step();
        world.meanwhile = [&]() { wrong = wrong || (world.status().state == State::Complete && !world.right()); };
        world.run(20s);
        CHECK_FALSE(wrong);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
        CHECK(world.vehicle.lists == 2);                // with the first one
        world.vehicle.table[3].bits = std::bit_cast<uint32_t>(4.f);
        says(world, 3);
        CHECK(world.right());
    }
}

TEST_CASE("nobody can tell whether it is the same vehicle: not complete any more, not mixed, and not asked for ever")
{
    for (const bool answers : {false, true}) {          // it says that it has no number, or nothing
        CAPTURE(answers);
        ParamWorld world(ParamVehicle(kArduPilot, 50));
        world.vehicle.uid2 = 0;
        CHECK(world.load().state == State::Complete);
        auto next = other(kArduPilot, 50);
        next.uid2 = 0;
        next.answers = answers;
        replace(world, std::move(next));
        int questions = 0;
        world.toVehicle = [&](const auto &message) { questions += message.msgid == MAVLINK_MSG_ID_COMMAND_LONG; return 1; };
        world.run(20s);
        says(world, 3);
        CHECK(world.status().state == State::Outdated);
        CHECK_FALSE(world.status().why.empty());
        CHECK(world.params.list(1).at("P0003").value.value == std::variant<int64_t, float>(3.5f));
        CHECK(world.vehicle.lists == 0);
        CHECK(questions >= 1);
        CHECK(questions <= 5);
        world.vehicle.answers = true;
        CHECK(world.load().state == State::Complete);
        CHECK(world.right());
    }
}

TEST_CASE("the vehicle is gone while its list is read, and another one comes: its own list is read")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.params.load(1);
    world.run(500ms);
    replace(world, other(kArduPilot, 40));
    CHECK(world.status().state == State::Incomplete);
    world.run(10s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("one parameter is read by its name, now")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        CHECK(world.load().state == State::Complete);
        world.vehicle.table[20].bits = std::bit_cast<uint32_t>(3.25f);
        std::vector<dh::Params::ReadResult> results;
        const auto keep = [&](const auto &result) { results.push_back(result); };
        world.toVehicle = [n = 0](const auto &message) mutable { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ && ++n <= 2 ? 0 : 1; };
        world.params.read(1, "P0020", keep);
        CHECK(results.empty());
        world.run(5s);
        REQUIRE(results.size() == 1);
        REQUIRE(results[0].param);
        CHECK(results[0].param->value.value == std::variant<int64_t, float>(3.25f));
        CHECK(world.params.list(1).at("P0020").value.value == std::variant<int64_t, float>(3.25f));
        CHECK(world.vehicle.names.back() == "P0020");
        world.run(10s);
        CHECK(results.size() == 1);
    }
}

TEST_CASE("single ones that somebody reads count too: never more requests than ArduPilot has room for")
{
    for (const bool loading : {false, true}) {
        CAPTURE(loading);
        ParamWorld world(ParamVehicle(kArduPilot, 600));
        world.toApp = [&world](const auto &message) {       // half of the list is lost
            return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && world.vehicle.reads.empty() && world.vehicle.names.empty()
                && mavlink_msg_param_value_get_param_index(&message) % 2 ? 0 : 1;
        };
        if (loading) {
            world.params.load(1);
            for (int i = 0; i < 300 && world.vehicle.reads.empty(); ++i) {
                world.step();
            }
            REQUIRE_FALSE(world.vehicle.reads.empty());
        }
        int came = 0;
        for (int i = 0; i < 40; ++i) {
            world.params.read(1, world.vehicle.table[size_t(i)].name, [&, i](const auto &result) {
                came += result.param && result.param->value.value == std::variant<int64_t, float>(float(i) + 0.5f);
            });
        }
        // What the vehicle has not answered, and what is on its way to it
        size_t most = 0;
        world.meanwhile = [&]() { most = std::max(most, world.vehicle.waiting()); };
        world.run(3s);
        CHECK(came == 40);                                  // they do not wait until the list has ended
        world.run(40s);
        CHECK(most <= 10);
        CHECK(world.vehicle.dropped == 0);
        CHECK(world.status().state == (loading ? State::Complete : State::None));
        CHECK((!loading || world.right()));
    }
}

TEST_CASE("one parameter that cannot be read: why, at once when the vehicle says it, else after 5 requests")
{
    ParamWorld world(ParamVehicle(kArduPilot, 5));
    std::vector<dh::Params::ReadResult> results;
    const auto keep = [&](const auto &result) { results.push_back(result); };
    world.params.read(1, "NO_SUCH", keep);
    world.run(500ms);
    REQUIRE(results.size() == 1);
    CHECK_FALSE(results[0].param);
    CHECK_FALSE(results[0].why.empty());

    world.vehicle.answers = false;
    int sent = 0;
    world.toVehicle = [&](const auto &message) { sent += message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ; return 1; };
    world.params.read(1, "P0001", keep);
    world.run(7s);
    CHECK(results.size() == 1);
    world.run(2s);
    CHECK(results.size() == 2);
    CHECK(sent == 5);

    world.params.read(9, "P0001", keep);
    world.params.read(1, "SEVENTEEN_LETTERS", keep);    // no vehicle can have it
    world.run(200ms);
    REQUIRE(results.size() == 4);
    CHECK(sent == 5);
}

TEST_CASE("PX4 has no such parameter: said at once, whatever index stands in the error")
{
    for (const int index : {0, 3, 4711, -2}) {
        CAPTURE(index);
        ParamWorld world(ParamVehicle(kPx4, 5));
        world.vehicle.rubbish = index;
        std::vector<dh::Params::ReadResult> results;
        world.params.read(1, "NO_SUCH", [&](const auto &result) { results.push_back(result); });
        world.run(500ms);
        REQUIRE(results.size() == 1);
        CHECK_FALSE(results[0].param);
        CHECK(results[0].why.find("no such parameter") != std::string::npos);
    }
}

TEST_CASE("an error about a name does not end the reading of the index that happens to stand in it")
{
    ParamWorld world(ParamVehicle(kPx4, 100));
    world.toApp = [n = 0](const auto &message) mutable {
        return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && mavlink_msg_param_value_get_param_index(&message) == 40 && ++n <= 3 ? 0 : 1;
    };
    world.meanwhile = [&]() { world.wire->handler->received(Vehicle::bytes(world.vehicle.error("NO_SUCH", 40, MAV_PARAM_ERROR_DOES_NOT_EXIST))); };
    CHECK(world.load().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("an error for another ground station is no answer to us")
{
    ParamWorld world(ParamVehicle(kPx4, 5));
    std::vector<dh::Params::ReadResult> results;
    world.toVehicle = [n = 0](const auto &message) mutable { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ && ++n == 1 ? 0 : 1; };
    world.params.read(1, "P0001", [&](const auto &result) { results.push_back(result); });
    world.run(500ms);
    world.wire->handler->received(Vehicle::bytes(world.vehicle.error("P0001", 0, MAV_PARAM_ERROR_PERMISSION_DENIED, 240)));
    world.run(3s);
    REQUIRE(results.size() == 1);
    CHECK(results[0].param);
}

TEST_CASE("what the vehicle says about a value that somebody has written is no answer to a reading")
{
    ParamWorld world(ParamVehicle(kPx4, 5));
    std::vector<dh::Params::ReadResult> results;
    world.toVehicle = [n = 0](const auto &message) mutable { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ && ++n == 1 ? 0 : 1; };
    world.params.read(1, "P0001", [&](const auto &result) { results.push_back(result); });
    world.run(500ms);
    world.wire->handler->received(Vehicle::bytes(world.vehicle.error("P0001", -1, MAV_PARAM_ERROR_TYPE_MISMATCH)));
    world.run(3s);
    REQUIRE(results.size() == 1);
    CHECK(results[0].param);
}

TEST_CASE("two vehicles: each has a list of its own")
{
    ParamWorld world(ParamVehicle(kArduPilot, 120));
    ParamVehicle second(kPx4, 80);
    second.systemId = 2;
    second.table[0] = {"P0001", MAV_PARAM_TYPE_INT32, 42};
    second.table[1] = {"ONLY_2", MAV_PARAM_TYPE_INT32, 0x7FC00001};
    world.toVehicle = [&](const auto &message) { second.handle(message); return 1; };
    int beat = 0;
    world.meanwhile = [&]() {
        if (beat++ % 10 == 0) {
            world.wire->handler->received(second.heartbeat());
        }
        for (const auto &message : second.step()) {
            world.wire->handler->received(Vehicle::bytes(message));
        }
    };
    world.step();
    world.params.load(2);
    CHECK(world.load().state == State::Complete);
    world.run(5s);
    CHECK(world.right());
    CHECK(world.params.status(2).state == State::Complete);
    const auto list = world.params.list(2);
    CHECK(list.size() == 80);
    CHECK(list.at("P0001").value.value == std::variant<int64_t, float>(int64_t(42)));
    CHECK(list.at("ONLY_2").value.value == std::variant<int64_t, float>(int64_t(0x7FC00001)));
}

// Writing

namespace {
using How = dh::Params::Written::How;
using Number = std::variant<int64_t, float>;

/// Five parameters: P0000 to P0002 are floats with 0.5, 1.5 and 2.5, WHOLE and SMALL are whole numbers
struct WriteWorld : ParamWorld
{
    std::vector<dh::Params::WriteResult> results;

    explicit WriteWorld(uint8_t autopilot) : ParamWorld(made(autopilot))
    {
        CHECK(load().state == State::Complete);
    }
    static ParamVehicle made(uint8_t autopilot)
    {
        ParamVehicle vehicle(autopilot, 3);
        const auto whole = [&](int32_t number) { return autopilot == kPx4 ? uint32_t(number) : std::bit_cast<uint32_t>(float(number)); };
        vehicle.table.push_back({"WHOLE", MAV_PARAM_TYPE_INT32, whole(7)});
        vehicle.table.push_back({"SMALL", MAV_PARAM_TYPE_INT8, whole(-1)});
        return vehicle;
    }
    void write(std::vector<dh::Params::Change> changes)
    {
        params.write(1, std::move(changes), [this](const auto &result) { results.push_back(result); });
    }
    /// The only result, after it has come
    dh::Params::WriteResult written(std::vector<dh::Params::Change> changes, std::chrono::seconds most = 40s)
    {
        results.clear();
        write(std::move(changes));
        CHECK(results.empty());
        for (auto passed = 0ms; passed < most && results.empty(); passed += 100ms) {
            step();
        }
        REQUIRE(results.size() == 1);
        return results[0];
    }
    Number has(const std::string &name) const { return params.list(1).at(name).value.value; }
};

const auto isSet = [](const mavlink_message_t &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_SET; };
const auto isRead = [](const mavlink_message_t &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_READ; };
const auto isValue = [](const mavlink_message_t &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE; };
} // namespace

TEST_CASE("written: only when the vehicle has confirmed exactly this value, one after the other")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        WriteWorld world(autopilot);
        const int32_t large = autopilot == kPx4 ? -1062731519 : 123078;
        size_t atOnce = 0, before = 0;
        world.meanwhile = [&]() { atOnce = std::max(atOnce, world.vehicle.sets.size() - before); before = world.vehicle.sets.size(); };
        const auto result = world.written({{"P0001", 0.0041f}, {"WHOLE", int64_t(large)}, {"P0000", int64_t(3)}});
        REQUIRE(result.size() == 3);
        for (const auto &one : result) {
            CAPTURE(one.name);
            CHECK(one.how == How::Written);
            CHECK(one.why.empty());
        }
        CHECK(result[0].name == "P0001");
        CHECK(world.vehicle.sets == std::vector<std::string>{"P0001", "WHOLE", "P0000"});
        CHECK(atOnce == 1);
        CHECK(world.right());
        CHECK(world.has("P0001") == Number(0.0041f));
        CHECK(world.has("WHOLE") == Number(int64_t(large)));
        CHECK(world.has("P0000") == Number(3.f));
        world.run(20s);
        CHECK(world.vehicle.sets.size() == 3);
        CHECK(world.results.size() == 1);
        CHECK(world.right());
    }
}

TEST_CASE("the old value stays in the list until the vehicle has confirmed the new one")
{
    WriteWorld world(kArduPilot);
    world.toVehicle = [](const auto &message) { return isSet(message) ? 0 : 1; };
    world.write({{"P0001", 9.f}});
    world.run(1s);
    CHECK(world.has("P0001") == Number(1.5f));
    world.toVehicle = [](const auto &) { return 1; };
    world.run(2s);
    CHECK(world.has("P0001") == Number(9.f));
}

TEST_CASE("the write is lost, or its answer: written all the same, and not sent more often than needed")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool answer : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(answer);
            WriteWorld world(autopilot);
            int sent = 0, came = 0;
            world.toVehicle = [&](const auto &message) { return isSet(message) && ++sent <= 2 && !answer ? 0 : 1; };
            world.toApp = [&](const auto &message) { return isValue(message) && ++came <= 2 && answer ? 0 : 1; };
            const auto result = world.written({{"P0001", 9.f}});
            CHECK(result[0].how == How::Written);
            CHECK(sent >= 2);
            CHECK(sent <= 3);
            CHECK(world.right());
        }
    }
}

TEST_CASE("the write never arrives: the vehicle is asked and has the old value, and those after it are not sent")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        WriteWorld world(autopilot);
        int sent = 0;
        world.toVehicle = [&](const auto &message) {
            char name[17] = {};
            if (isSet(message)) {
                (void) mavlink_msg_param_set_get_param_id(&message, name);
            }
            const bool lost = std::string(name) == "P0001";
            sent += lost;
            return lost ? 0 : 1;
        };
        const auto result = world.written({{"P0000", 8.f}, {"P0001", 9.f}, {"P0002", 10.f}, {"WHOLE", int64_t(1)}});
        REQUIRE(result.size() == 4);
        CHECK(result[0].how == How::Written);
        CHECK(result[1].how == How::OldValue);
        CHECK_FALSE(result[1].why.empty());
        CHECK(result[2].how == How::NotSent);
        CHECK(result[3].how == How::NotSent);
        CHECK(sent == 5);
        CHECK(world.vehicle.sets == std::vector<std::string>{"P0000"});
        CHECK(world.right());
    }
}

TEST_CASE("all answers to the write are lost, but the reading after it gets through: written")
{
    WriteWorld world(kArduPilot);
    int reads = 0;
    world.toVehicle = [&](const auto &message) { reads += isRead(message); return 1; };
    world.toApp = [&](const auto &message) { return isValue(message) && reads == 0 ? 0 : 1; };
    CHECK(world.written({{"P0001", 9.f}})[0].how == How::Written);
    CHECK(world.vehicle.sets.size() == 5);
    CHECK(world.right());
}

TEST_CASE("no answer to anything: it is not known, and nobody says that it was not written")
{
    WriteWorld world(kPx4);
    world.toApp = [](const auto &message) { return isValue(message) ? 0 : 1; };
    const auto result = world.written({{"P0001", 9.f}, {"P0002", 9.f}});
    CHECK(result[0].how == How::Unknown);
    CHECK_FALSE(result[0].why.empty());
    CHECK(result[1].how == How::NotSent);
    CHECK(world.vehicle.sets.size() == 5);
}

TEST_CASE("the vehicle makes another value of it: that is not written")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        WriteWorld world(autopilot);
        world.vehicle.insists["P0001"] = std::bit_cast<uint32_t>(8.75f);
        const auto result = world.written({{"P0001", 9.f}, {"P0002", 9.f}});
        CHECK(result[0].how == How::OtherValue);
        CHECK_FALSE(result[0].why.empty());
        CHECK(result[1].how == How::NotSent);
        CHECK(world.vehicle.sets.size() <= 5);
        CHECK(world.has("P0001") == Number(8.75f));
        CHECK(world.right());
    }
}

TEST_CASE("the vehicle refuses: said at once with its reason, and sent once")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        WriteWorld world(autopilot);
        world.vehicle.refuses["P0001"] = MAV_PARAM_ERROR_READ_ONLY;
        world.vehicle.rubbish = 17;
        const auto result = world.written({{"P0001", 9.f}, {"P0002", 9.f}}, 1s);
        CHECK(result[0].how == How::Refused);
        CHECK(result[0].why.find("read") != std::string::npos);
        CHECK(result[1].how == How::NotSent);
        CHECK(world.vehicle.sets.size() == 1);
        CHECK(world.right());
    }
}

TEST_CASE("the vehicle refuses another ground station, or another parameter: no matter of ours")
{
    WriteWorld world(kPx4);
    int sent = 0;
    world.toVehicle = [&](const auto &message) { return isSet(message) && ++sent == 1 ? 0 : 1; };
    world.write({{"P0001", 9.f}});
    world.run(500ms);
    world.wire->handler->received(Vehicle::bytes(world.vehicle.error("P0001", 0, MAV_PARAM_ERROR_READ_ONLY, 240)));
    world.wire->handler->received(Vehicle::bytes(world.vehicle.error("P0002", 1, MAV_PARAM_ERROR_READ_ONLY)));
    world.run(3s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0][0].how == How::Written);
}

TEST_CASE("what cannot be right is not sent, and neither are the others with it")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        WriteWorld world(autopilot);
        std::vector<dh::Params::Change> wrong{
            {"NO_SUCH", 1.f},
            {"P0001", std::numeric_limits<float>::quiet_NaN()},
            {"P0001", std::numeric_limits<float>::infinity()},
            {"WHOLE", 1.5f},
            {"WHOLE", int64_t(1) << 31},
            {"SMALL", int64_t(128)},
            {"_HASH_CHECK", int64_t(1)},
            {"", 1.f},
            {"P0000", 5.f},                             // twice in one call
        };
        if (autopilot == kArduPilot) {
            wrong.push_back({"WHOLE", int64_t(16777217)});      // a float cannot hold it
        }
        for (const auto &one : wrong) {
            CAPTURE(one.name);
            const auto result = world.written({{"P0000", 8.f}, one, {"P0002", 9.f}}, 1s);
            REQUIRE(result.size() == 3);
            CHECK(result[0].how == How::NotSent);
            CHECK(result[0].why.empty());
            CHECK(result[1].how == How::NotSent);
            CHECK_FALSE(result[1].why.empty());
            CHECK(result[2].how == How::NotSent);
        }
        CHECK(world.vehicle.sets.empty());
        CHECK(world.right());
    }
}

TEST_CASE("nothing is written to a vehicle whose parameters are not known, are being read, or may be those of another one")
{
    ParamWorld world(ParamVehicle(kArduPilot, 900));
    std::vector<dh::Params::WriteResult> results;
    const auto keep = [&](const auto &result) { results.push_back(result); };
    world.params.write(9, {{"P0001", 9.f}}, keep);      // no such vehicle
    world.params.write(1, {{"P0001", 9.f}}, keep);      // never read
    world.run(200ms);
    CHECK(results.size() == 2);
    world.params.load(1);
    world.run(200ms);
    REQUIRE(world.status().state == State::Loading);
    world.params.write(1, {{"P0001", 9.f}}, keep);
    world.run(200ms);
    REQUIRE(results.size() == 3);
    for (const auto &result : results) {
        CHECK(result.at(0).how == How::NotSent);
        CHECK_FALSE(result.at(0).why.empty());
    }
    world.run(10s);
    CHECK(world.vehicle.sets.empty());
}

TEST_CASE("another value comes while ours is on its way: that is no answer, and ours is written all the same")
{
    WriteWorld world(kArduPilot);
    int sent = 0;
    world.toVehicle = [&](const auto &message) { return isSet(message) && ++sent == 1 ? 0 : 1; };
    world.write({{"P0001", 9.f}});
    world.run(300ms);
    world.vehicle.table[1].bits = std::bit_cast<uint32_t>(4.f);         // another ground station
    world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[1], 65535, 5)));
    world.run(200ms);
    CHECK(world.results.empty());
    world.run(3s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0][0].how == How::Written);
    CHECK(world.right());
}

TEST_CASE("nothing is written while the list is read again, though the old one is there")
{
    WriteWorld world(kPx4);
    world.params.load(1);
    world.write({{"P0001", 9.f}});
    world.run(200ms);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0][0].how == How::NotSent);
    CHECK_FALSE(world.results[0][0].why.empty());
    world.run(5s);
    CHECK(world.vehicle.sets.empty());
    CHECK(world.status().state == State::Complete);
}

TEST_CASE("a list that waits for a write to end does not disturb it")
{
    WriteWorld world(kPx4);
    int sent = 0;
    world.toVehicle = [&](const auto &message) { return isSet(message) && ++sent <= 2 ? 0 : 1; };
    world.write({{"P0001", 9.f}});
    world.run(300ms);
    const int lists = world.vehicle.lists;
    world.params.load(1);
    world.run(1s);
    CHECK(world.status().state == State::Loading);
    CHECK(world.vehicle.lists == lists);
    world.run(10s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0][0].how == How::Written);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("two calls: the second one waits, and is made even when the first one has failed")
{
    WriteWorld world(kArduPilot);
    world.vehicle.refuses["P0001"] = MAV_PARAM_ERROR_PERMISSION_DENIED;
    world.write({{"P0001", 9.f}});
    world.write({{"P0002", 9.f}});
    world.run(2s);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[0][0].how == How::Refused);
    CHECK(world.results[1][0].how == How::Written);
    CHECK(world.right());
}

TEST_CASE("a late old value after a write does not take the place of the new one")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        WriteWorld world(autopilot);
        CHECK(world.written({{"P0001", 8.f}})[0].how == How::Written);
        CHECK(world.written({{"P0001", 9.f}})[0].how == How::Written);
        auto late = world.vehicle.table[1];
        late.bits = std::bit_cast<uint32_t>(8.f);
        world.wire->handler->received(Vehicle::bytes(world.vehicle.value(late, 1, 5)));
        CHECK(world.has("P0001") == Number(9.f));
        world.run(2s);
        CHECK(world.has("P0001") == Number(9.f));
        CHECK(world.right());
    }
}

TEST_CASE("another ground station changes it right after our write: the new value is taken when the vehicle says it again")
{
    WriteWorld world(kArduPilot);
    CHECK(world.written({{"P0001", 9.f}})[0].how == How::Written);
    world.vehicle.table[1].bits = std::bit_cast<uint32_t>(4.f);
    world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[1], 65535, 5)));
    world.run(1s);
    CHECK(world.has("P0001") == Number(4.f));
    world.run(10s);                                     // later such a value counts at once
    CHECK(world.written({{"P0002", 9.f}})[0].how == How::Written);
    world.run(6s);
    world.vehicle.table[2].bits = std::bit_cast<uint32_t>(5.f);
    world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[2], 65535, 5)));
    CHECK(world.has("P0002") == Number(5.f));
}

TEST_CASE("a late old value while the same is written again: that is no confirmation, and nothing is sent without end")
{
    WriteWorld world(kArduPilot);
    world.toVehicle = [](const auto &message) { return isSet(message) ? 0 : 1; };
    world.meanwhile = [&]() { world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[1], 65535, 5))); };
    const auto result = world.written({{"P0001", 9.f}});
    CHECK(result[0].how == How::OldValue);
    CHECK(world.right());
}

TEST_CASE("the vehicle gets lost while it is written: not known, and never sent again by itself")
{
    WriteWorld world(kPx4);
    int sent = 0;
    world.toVehicle = [&](const auto &message) { sent += isSet(message); return 0; };
    world.toApp = [](const auto &) { return 0; };
    world.write({{"P0001", 9.f}, {"P0002", 9.f}});
    world.beats = false;
    world.run(6s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0][0].how == How::Unknown);
    CHECK(world.results[0][1].how == How::NotSent);
    const int before = sent;
    world.beats = true;
    world.toVehicle = [&](const auto &message) { sent += isSet(message); return 1; };
    world.toApp = [](const auto &) { return 1; };
    world.run(20s);
    CHECK(sent == before);
    CHECK(world.vehicle.sets.empty());

    world.beats = false;
    world.run(5s);
    CHECK(world.written({{"P0001", 9.f}}, 1s)[0].how == How::NotSent);
    CHECK(sent == before);
}

TEST_CASE("while it is written the vehicle says that it is another one: nothing more is sent to it")
{
    WriteWorld world(kPx4);
    int sent = 0;
    world.toVehicle = [&](const auto &message) { sent += isSet(message); return isSet(message) ? 0 : 1; };
    world.write({{"P0001", 9.f}, {"P0002", 9.f}});
    world.run(300ms);
    CHECK(sent == 1);
    world.vehicle.uid2 = 8;
    world.wire->handler->received(Vehicle::bytes(world.vehicle.version()));
    world.run(20s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0][0].how == How::Unknown);
    CHECK(world.results[0][1].how == How::NotSent);
    CHECK(sent == 1);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("the link refuses to send: not sent, not unknown")
{
    WriteWorld world(kPx4);
    world.wire->takes = false;
    const auto result = world.written({{"P0001", 9.f}});
    CHECK(result[0].how == How::NotSent);
    CHECK_FALSE(result[0].why.empty());
    CHECK(world.vehicle.sets.empty());
}

/// The write of P0001 switches others on: the answer to it says already how many there are now
struct SwitchWorld : WriteWorld
{
    std::vector<State> states{State::Complete};
    std::string why;                                    ///< while it was Outdated

    explicit SwitchWorld(uint8_t autopilot) : WriteWorld(autopilot)
    {
        toVehicle = [this](const auto &message) {
            if (isSet(message) && idOf(message) == "P0001" && vehicle.table.size() == 5) {
                vehicle.insert(0, added(4));
            }
            return 1;
        };
        meanwhile = [this]() {
            const auto is = status();
            if (states.back() != is.state) {
                states.push_back(is.state);
            }
            if (is.state == State::Outdated) {
                why = is.why;
            }
        };
    }
    static std::string idOf(const mavlink_message_t &message)
    {
        char name[17] = {};
        (void) mavlink_msg_param_set_get_param_id(&message, name);
        return name;
    }
};

TEST_CASE("a write switches other parameters on: the list is not right any more, and is read again")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        SwitchWorld world(autopilot);
        const int lists = world.vehicle.lists;
        CHECK(world.written({{"P0001", 9.f}})[0].how == How::Written);
        world.run(10s);
        CHECK(world.states == std::vector{State::Complete, State::Outdated, State::Loading, State::Complete});
        CHECK_FALSE(world.why.empty());
        CHECK(world.vehicle.lists == lists + 1);
        CHECK(world.status().count == 9);
        CHECK(world.right());
    }
}

TEST_CASE("a write is being made though the list is already outdated, and another vehicle comes: nothing of it goes to that one")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool sent : {true, false}) {
            for (const bool armed : {false, true}) {
                CAPTURE(int(autopilot));
                CAPTURE(sent);
                CAPTURE(armed);
                SwitchWorld world(autopilot);
                int toOld = 0, toNew = 0;
                const auto switches = world.toVehicle;
                world.toVehicle = [&](const auto &message) {
                    if (isSet(message) && SwitchWorld::idOf(message) == "P0002") {
                        ++(world.vehicle.uid2 == 8 ? toNew : toOld);
                        return world.vehicle.uid2 == 8 ? 1 : 0;     // the old one does not get it
                    }
                    return switches(message);
                };
                world.toApp = [&](const auto &message) {
                    if (isValue(message) && ::idOf(message) == "P0001" && !sent) {
                        world.wire->takes = false;
                    }
                    return 1;
                };
                world.write({{"P0001", 9.f}, {"P0002", 9.f}});
                world.write({{"P0003", 9.f}});
                for (int i = 0; i < 50 && world.status().state != State::Outdated; ++i) {
                    world.step();
                }
                REQUIRE(world.status().state == State::Outdated);
                world.step();
                REQUIRE(world.results.empty());
                REQUIRE(toOld == int(sent));
                world.toApp = [](const auto &) { return 1; };
                world.wire->takes = true;
                world.vehicle.uid2 = 8;
                world.vehicle.armed = armed;
                world.wire->handler->received(world.vehicle.heartbeat());
                world.wire->handler->received(Vehicle::bytes(world.vehicle.version()));
                world.run(20s);
                CHECK(toNew == 0);
                CHECK(toOld == int(sent));
                REQUIRE(world.results.size() == 2);
                CHECK(world.results[0][0].how == How::Written);
                CHECK(world.results[0][1].how == (sent ? How::Unknown : How::NotSent));
                CHECK(world.results[0][1].why.find("another vehicle") != std::string::npos);
                CHECK(world.results[1][0].how == How::NotSent);
                CHECK(world.results[1][0].why.find("another vehicle") != std::string::npos);
                CHECK(world.vehicle.sets == std::vector<std::string>{"P0001"});
                CHECK(world.status().state == (armed ? State::Outdated : State::Complete));
                CHECK((armed || world.right()));
            }
        }
    }
}

TEST_CASE("a value is being asked for again though the list is already outdated, and another vehicle comes: that one is not asked")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        SwitchWorld world(autopilot);
        world.vehicle.armed = true;                             // so that the outdated list stays
        world.run(2s);
        CHECK(world.written({{"P0001", 9.f}})[0].how == How::Written);
        world.step();
        REQUIRE(world.status().state == State::Outdated);
        world.vehicle.names.clear();
        auto late = *std::find_if(world.vehicle.table.begin(), world.vehicle.table.end(), [](const auto &one) { return one.name == "P0001"; });
        late.bits = std::bit_cast<uint32_t>(4.f);               // may be from before our write: it is asked again
        world.wire->handler->received(Vehicle::bytes(world.vehicle.value(late, 65535, uint16_t(world.vehicle.table.size()))));
        world.vehicle.uid2 = 8;
        world.wire->handler->received(Vehicle::bytes(world.vehicle.version()));
        world.run(20s);
        CHECK(std::count(world.vehicle.names.begin(), world.vehicle.names.end(), "P0001") == 0);
        CHECK(world.status().state == State::Outdated);
    }
}

TEST_CASE("a write switches other parameters on while it is armed: the long list is read only when it is not")
{
    SwitchWorld world(kArduPilot);
    world.vehicle.armed = true;
    world.run(2s);
    const int lists = world.vehicle.lists;
    CHECK(world.written({{"P0001", 9.f}})[0].how == How::Written);
    world.run(20s);
    CHECK(world.status().state == State::Outdated);
    CHECK(world.vehicle.lists == lists);
    CHECK(world.has("P0001") == Number(9.f));
    world.vehicle.armed = false;
    world.run(10s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.vehicle.lists == lists + 1);
    CHECK(world.right());
}

TEST_CASE("it has another number of parameters, is lost, and nobody can tell whether the same one is back: not read by itself")
{
    SwitchWorld world(kArduPilot);
    world.vehicle.armed = true;
    world.run(2s);
    CHECK(world.written({{"P0001", 9.f}})[0].how == How::Written);
    world.run(1s);
    REQUIRE(world.status().state == State::Outdated);
    const int lists = world.vehicle.lists;
    world.beats = false;
    world.run(5s);
    world.vehicle.armed = false;
    world.toApp = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION ? 0 : 1; };
    world.beats = true;
    world.run(20s);
    CHECK(world.status().state == State::Outdated);
    CHECK(world.vehicle.lists == lists);
}

TEST_CASE("it is back with another number of parameters, and says so before it has said who it is: that is not forgotten")
{
    WriteWorld world(kArduPilot);
    auto same = world.vehicle;
    same.insert(0, added(4));
    replace(world, same);
    REQUIRE(world.status().state == State::Complete);       // nobody has looked yet
    world.wire->handler->received(world.vehicle.heartbeat());
    says(world, 1);                                         // the only one that says it
    const int lists = world.vehicle.lists;
    world.run(10s);
    CHECK(world.vehicle.lists == lists + 1);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("a write switches other parameters on: the rest of it is written, and the next one is not begun on an old list")
{
    SwitchWorld world(kArduPilot);
    world.write({{"P0001", 9.f}, {"P0002", 9.f}});
    world.write({{"P0000", 9.f}});
    world.run(10s);
    REQUIRE(world.results.size() == 2);
    CHECK(world.results[0][0].how == How::Written);
    CHECK(world.results[0][1].how == How::Written);
    CHECK(world.results[1][0].how == How::NotSent);
    CHECK_FALSE(world.results[1][0].why.empty());
    CHECK(world.vehicle.sets == std::vector<std::string>{"P0001", "P0002"});
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("a late message of the list says how many there were: that changes nothing")
{
    WriteWorld world(kArduPilot);
    const int lists = world.vehicle.lists;
    world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.table[0], 0, 3)));
    world.run(3s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.vehicle.lists == lists);
}

TEST_CASE("the vehicle contradicts itself about its encoding: a write says that, and not that the value is wrong")
{
    WriteWorld world(kArduPilot);
    mavlink_autopilot_version_t values{};
    values.capabilities = MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_BYTEWISE;
    values.uid2[17] = world.vehicle.uid2;
    mavlink_message_t message{};
    (void) mavlink_msg_autopilot_version_encode(1, MAV_COMP_ID_AUTOPILOT1, &message, &values);
    world.wire->handler->received(Vehicle::bytes(message));
    const auto result = world.written({{"WHOLE", int64_t(5)}});
    CHECK(result[0].how == How::NotSent);
    CHECK(result[0].why == "it is not known how this autopilot sends whole numbers");
    CHECK(world.vehicle.sets.empty());
}

TEST_CASE("writes count too: never more requests than ArduPilot has room for")
{
    // Nothing is answered, so whatever has been sent for the first time is still open
    const auto name = [](const mavlink_message_t &message) {
        char text[17] = {};
        (void) (isSet(message) ? mavlink_msg_param_set_get_param_id(&message, text) : mavlink_msg_param_request_read_get_param_id(&message, text));
        return (isSet(message) ? "set " : "read ") + std::string(text);
    };
    enum class Case { WriteFirst, ReadsFirst, Settled, SettledLast };
    for (const Case order : {Case::WriteFirst, Case::ReadsFirst, Case::Settled, Case::SettledLast}) {
        CAPTURE(int(order));
        ParamWorld world(ParamVehicle(kArduPilot, 60));
        REQUIRE(world.load().state == State::Complete);
        int written = 0, came = 0;
        const auto write = [&](float value) {
            world.params.write(1, {{"P0050", value}}, [&](const auto &result) { written += result[0].how == How::Written; });
        };
        const auto read = [&]() {
            for (size_t i = 0; i < 40; ++i) {
                world.params.read(1, world.vehicle.table[i].name, [&](const auto &result) { came += result.param.has_value(); });
            }
        };
        const auto lateOldValue = [&]() {                   // is asked about
            auto late = world.vehicle.table[50];
            late.bits = std::bit_cast<uint32_t>(50.5f);
            world.wire->handler->received(Vehicle::bytes(world.vehicle.value(late, 65535, 60)));
        };
        if (order == Case::Settled || order == Case::SettledLast) {
            write(9.f);
            world.run(1s);
            REQUIRE(written == 1);
        }
        if (order == Case::Settled) {
            lateOldValue();
        }
        std::set<std::string> open;
        bool silent = true;
        world.toVehicle = [&](const auto &message) {
            if (silent && (isSet(message) || isRead(message))) {
                open.insert(name(message));
            }
            return silent ? 0 : 1;
        };
        if (order == Case::ReadsFirst) {
            read();
            world.run(300ms);
            write(9.f);
        } else if (order == Case::SettledLast) {
            read();
            world.run(300ms);
            lateOldValue();
        } else {
            if (order == Case::WriteFirst) {
                write(9.f);
            }
            read();
        }
        world.run(1s);
        CHECK(open.size() == 10);
        silent = false;
        world.run(20s);
        CHECK(written == 1);
        CHECK(came == 40);
        CHECK(world.right());
    }
}

TEST_CASE("the answer to a write may ask for the next one")
{
    WriteWorld world(kArduPilot);
    int done = 0;
    world.params.write(1, {{"P0001", 9.f}}, [&](const auto &) {
        ++done;
        world.params.write(1, {{"P0002", 9.f}}, [&](const auto &result) { done += result[0].how == How::Written; });
    });
    world.run(2s);
    CHECK(done == 2);
    CHECK(world.right());
}

// Two addresses, as with UDP

namespace {
struct TwoWorld : World
{
    std::shared_ptr<Wire> wire;
    int id = 0, beat = 0;
    ParamVehicle one{kArduPilot, 1500}, two{kArduPilot, 1500};     ///< 1.5 s: the second one comes meanwhile
    bool firstSpeaks = true, secondSpeaks = false;
    dh::Params params{engine, [this]() { return now; }};
    TwoWorld()
    {
        std::tie(wire, id) = link();
        wire->many = true;
        for (auto &entry : two.table) {
            entry.bits = std::bit_cast<uint32_t>(-1.f);
        }
        wire->handler->received(one.heartbeat(), 1);
    }
    void run(std::chrono::milliseconds time)
    {
        for (auto passed = 0ms; passed < time; passed += 100ms) {
            now += 100ms;
            const bool full = beat++ % 10 == 0;
            for (auto [vehicle, peer] : {std::pair(&one, 1u), std::pair(&two, 2u)}) {
                for (const auto &message : wire->takeSent(peer)) {
                    vehicle->handle(message);
                }
                if (!(peer == 1 ? firstSpeaks : secondSpeaks)) {
                    continue;
                }
                if (full) {
                    wire->handler->received(vehicle->heartbeat(), peer);
                }
                for (const auto &message : vehicle->step()) {
                    wire->handler->received(Vehicle::bytes(message), peer);
                }
            }
            engine.tick();
            params.tick();
        }
    }
    bool onlyOne() const
    {
        const auto list = params.list(1);
        return std::none_of(list.begin(), list.end(), [](const auto &entry) { return entry.second.value.value == std::variant<int64_t, float>(-1.f); });
    }
};

mavlink_message_t listRequest()
{
    mavlink_message_t message{};
    mavlink_param_request_list_t values{1, 1};
    (void) mavlink_msg_param_request_list_encode(255, 190, &message, &values);
    return message;
}
} // namespace

TEST_CASE("a second vehicle with the same id: its parameters are not mixed in, and the list begins again when it is gone")
{
    TwoWorld world;
    world.params.load(1);
    world.run(200ms);
    world.secondSpeaks = true;
    world.two.handle(listRequest());                    // another ground station has asked it
    world.run(10s);
    CHECK(world.engine.vehicle(1)->twoAddresses);
    CHECK(world.params.status(1).state == State::Loading);
    CHECK(world.onlyOne());
    world.secondSpeaks = false;
    world.run(10s);
    CHECK_FALSE(world.engine.vehicle(1)->twoAddresses);
    CHECK(world.params.status(1).state == State::Complete);
    CHECK(world.params.list(1).size() == 1500);
    CHECK(world.onlyOne());
    CHECK(world.one.lists == 2);
}

TEST_CASE("a second vehicle with the same id does not go away: the loading ends, and says why")
{
    TwoWorld world;
    world.params.load(1);
    world.run(200ms);
    world.secondSpeaks = true;
    world.run(60s);
    CHECK(world.params.status(1).state == State::Incomplete);
    CHECK(world.params.status(1).why.find("two addresses") != std::string::npos);
    CHECK(world.onlyOne());
}

TEST_CASE("a second vehicle with the same id comes and goes: the list does not begin again for ever")
{
    TwoWorld world;
    world.one.answers = false;
    world.params.load(1);
    for (int i = 0; i < 8; ++i) {
        world.run(1s);
        world.secondSpeaks = true;
        world.run(2s);
        CHECK(world.engine.vehicle(1)->twoAddresses);
        world.secondSpeaks = false;
        world.run(7s);
        CHECK_FALSE(world.engine.vehicle(1)->twoAddresses);
    }
    CHECK(world.params.status(1).state == State::Incomplete);
    CHECK_FALSE(world.params.status(1).why.empty());
    world.one.answers = true;                       // a new load() has all its rounds again
    world.params.load(1);
    world.run(5s);
    CHECK(world.params.status(1).state == State::Complete);
}

TEST_CASE("a second vehicle with the same id after the list, and the first one goes: the list of the second one is read")
{
    TwoWorld world;
    world.two.uid2 = 8;
    world.params.load(1);
    world.run(3s);
    CHECK(world.params.status(1).state == State::Complete);
    world.secondSpeaks = true;
    world.run(3s);
    CHECK(world.params.status(1).state == State::Outdated);
    CHECK(world.onlyOne());
    world.firstSpeaks = false;
    world.run(20s);
    CHECK(world.params.status(1).state == State::Complete);
    const auto list = world.params.list(1);
    CHECK(list.size() == 1500);
    CHECK(std::all_of(list.begin(), list.end(), [](const auto &one) { return one.second.value.value == std::variant<int64_t, float>(-1.f); }));
}

TEST_CASE("a second vehicle with the same id after the list: the values stay, and nobody calls them right any more")
{
    TwoWorld world;
    world.params.load(1);
    world.run(3s);
    CHECK(world.params.status(1).state == State::Complete);
    world.secondSpeaks = true;
    world.two.handle(listRequest());
    world.run(3s);
    CHECK(world.params.status(1).state == State::Outdated);
    CHECK_FALSE(world.params.status(1).why.empty());
    CHECK(world.params.list(1).size() == 1500);
    CHECK(world.onlyOne());
    world.secondSpeaks = false;
    world.run(20s);
    CHECK(world.params.status(1).state == State::Outdated);     // until somebody loads it again
    CHECK(world.one.lists == 1);
}

TEST_CASE("a second vehicle with the same id while one is written: it stops, and after that nothing is written until the list is read again")
{
    TwoWorld world;
    world.params.load(1);
    world.run(3s);
    REQUIRE(world.params.status(1).state == State::Complete);
    std::vector<dh::Params::WriteResult> results;
    const auto keep = [&](const auto &result) { results.push_back(result); };
    world.one.answers = false;
    world.params.write(1, {{"P0001", 9.f}, {"P0002", 9.f}}, keep);
    world.run(200ms);
    world.secondSpeaks = true;
    world.run(3s);
    REQUIRE(results.size() == 1);
    CHECK(results[0][0].how == How::Unknown);
    CHECK(results[0][1].how == How::NotSent);
    world.one.answers = true;
    world.secondSpeaks = false;
    world.run(10s);
    world.params.write(1, {{"P0001", 9.f}}, keep);
    world.run(1s);
    REQUIRE(results.size() == 2);
    CHECK(results[1][0].how == How::NotSent);
    CHECK_FALSE(results[1][0].why.empty());
    CHECK(world.one.sets.empty());
    CHECK(world.two.sets.empty());
}

namespace {
/// Nothing gets through in either direction. The vehicle goes on by itself
void cut(ParamWorld &world, std::chrono::milliseconds time, const std::function<void()> &midway = {})
{
    const auto toApp = std::exchange(world.toApp, [](const auto &) { return 0; });
    const auto toVehicle = std::exchange(world.toVehicle, [](const auto &) { return 0; });
    world.beats = false;
    world.run(time / 2);
    if (midway) {
        midway();
    }
    world.run(time / 2);
    world.beats = true;
    world.beat = 0;
    world.toApp = toApp;
    world.toVehicle = toVehicle;
}

/// After a cut. First only the missing ones: no other list than the `lists` before it. All are there then, but what had come before
/// the cut may be old, so the whole list is read after it (#183). The test looks how often
void missingThenAll(ParamWorld &world, std::chrono::milliseconds most, int lists)
{
    for (auto passed = 0ms; passed < most && world.status().state != State::Outdated; passed += 100ms) {
        world.step();
    }
    CHECK(world.status().state == State::Outdated);
    CHECK(world.status().why.find("cut") != std::string::npos);
    CHECK(world.right());
    CHECK(world.vehicle.lists == lists);
    world.run(20s);
}
} // namespace

TEST_CASE("the link is cut while the list is read: afterwards only the missing ones are asked for, and then the whole list once")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 1000));
        world.params.load(1);
        world.run(500ms);
        cut(world, 6s);
        const auto status = world.status();
        CHECK(status.state == State::Incomplete);
        CHECK(status.why.find("lost") != std::string::npos);
        REQUIRE(status.missing.size() > 100);
        REQUIRE(status.missing.size() < 900);
        world.vehicle.reads.clear();
        world.meanwhile = [&]() { CHECK((world.status().state != State::Loading || world.status().why.empty())); };
        missingThenAll(world, 120s, 1);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
        CHECK(world.vehicle.lists == 2);
        CHECK(std::vector<uint16_t>(world.vehicle.reads.begin(), world.vehicle.reads.end()) == status.missing);
    }
}

TEST_CASE("the link is cut while the list is read, and one that had come changes meanwhile: the old value is never called right (#183)")
{
    enum class Case { ArduPilot, Px4InHash, Px4Volatile };     // the hash of PX4 does not cover those that it calls volatile
    for (const Case which : {Case::ArduPilot, Case::Px4InHash, Case::Px4Volatile}) {
        CAPTURE(int(which));
        ParamWorld world(ParamVehicle(which == Case::ArduPilot ? kArduPilot : kPx4, 1000));
        world.params.load(1);
        world.run(500ms);
        cut(world, 10s, [&]() {                                 // it has not started again: another station has written it
            REQUIRE(world.status().state == State::Incomplete);
            REQUIRE(world.params.list(1).contains("P0003"));
            world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);
            world.vehicle.hash += which == Case::Px4InHash;
        });
        bool wrong = false;                                     // whatever it does instead: read all again, or say why not
        for (int i = 0; i < 1200; ++i) {
            world.step();
            wrong = wrong || (world.status().state == State::Complete && !world.right());
        }
        CHECK_FALSE(wrong);
        CHECK(world.vehicle.sets.empty());
    }
}

TEST_CASE("the list was cut, and the vehicle is back armed: what came before may be old, and the whole list waits until it is disarmed (#183)")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 1000));
        world.vehicle.armed = true;
        world.params.load(1);
        world.run(500ms);
        cut(world, 10s, [&]() { world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f); });
        world.run(60s);
        CHECK(world.status().state == State::Outdated);
        CHECK(world.status().why.find("cut") != std::string::npos);
        CHECK(world.status().why.find("armed") != std::string::npos);
        CHECK(world.params.list(1).size() == 1000);             // all of them can be seen
        CHECK(world.vehicle.lists == 1);
        world.vehicle.armed = false;
        world.run(20s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
        CHECK(world.vehicle.lists == 2);
    }
}

namespace {
/// Its list was complete, it was lost, and is back disarmed: the list is being read again, and some of it has come
void readsAgain(ParamWorld &world)
{
    CHECK(world.load().state == State::Complete);
    cut(world, 6s);
    const int lists = world.vehicle.lists;
    for (int i = 0; i < 100 && world.vehicle.lists == lists; ++i) {
        world.step();
    }
    world.run(300ms);
    REQUIRE(world.vehicle.lists == lists + 1);
    REQUIRE(world.status().state == State::Loading);
    REQUIRE(world.status().known > 0);
    REQUIRE(world.status().known < world.vehicle.table.size());
}
void arms(ParamWorld &world, bool armed)
{
    world.vehicle.armed = armed;
    world.beat = 0;                                             // it says so at once
}
} // namespace

TEST_CASE("armed while its list is read again: nothing more is asked for, and it is read from the beginning when it is disarmed")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 1000));
        readsAgain(world);
        const int lists = world.vehicle.lists;
        arms(world, true);
        world.toApp = [](const auto &message) { return isValue(message) && mavlink_msg_param_value_get_param_index(&message) % 10 == 0 ? 0 : 1; };
        world.run(200ms);
        world.vehicle.reads.clear();
        world.vehicle.names.clear();
        world.run(60s);
        CHECK(world.vehicle.lists == lists);
        CHECK(world.vehicle.reads.empty());                     // every tenth is missing
        CHECK(world.vehicle.names.empty());
        CHECK(world.status().state == State::Outdated);
        CHECK(world.status().why.find("lost") != std::string::npos);
        CHECK(world.status().why.find("armed") != std::string::npos);
        CHECK(world.status().known == 1000);
        CHECK(world.params.list(1).size() == 1000);             // the old one, all of it
        dh::Params::WriteResult result;
        world.params.write(1, {{"P0001", 9.f}}, [&](const auto &one) { result = one; });
        world.run(1s);
        REQUIRE(result.size() == 1);
        CHECK(result[0].how == How::NotSent);
        CHECK(result[0].why.find("disarmed") != std::string::npos);
        world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);        // had come already, and nobody says it
        world.toApp = [](const auto &) { return 1; };
        arms(world, false);
        world.run(20s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.status().why.empty());
        CHECK(world.right());
        CHECK(world.vehicle.lists == lists + 1);
        CHECK(world.vehicle.sets.empty());
    }
}

TEST_CASE("armed again and again while its list is read again: that is no reason to give up")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    readsAgain(world);
    for (int i = 0; i < 6; ++i) {
        arms(world, true);
        world.run(3s);
        CHECK(world.status().state == State::Outdated);
        arms(world, false);
        world.run(400ms);
        CHECK(world.status().state == State::Loading);
    }
    world.run(20s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("armed while its list is read again, and lost in flight: the list is read when it is back and disarmed")
{
    for (const bool lands : {false, true}) {
        CAPTURE(lands);
        ParamWorld world(ParamVehicle(kArduPilot, 1000));
        readsAgain(world);
        const int lists = world.vehicle.lists;
        arms(world, true);
        world.run(5s);
        cut(world, 10s, [&]() {
            CHECK(world.status().state == State::Incomplete);
            CHECK(world.params.list(1).size() == 1000);         // still the old one, and not the few that had come
            world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);
            world.vehicle.armed = !lands;
        });
        world.run(20s);
        if (!lands) {
            CHECK(world.status().state == State::Outdated);
            CHECK(world.status().why.find("armed") != std::string::npos);
            CHECK(world.vehicle.lists == lists);
            arms(world, false);
            world.run(20s);
        }
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
        CHECK(world.vehicle.lists == lists + 1);
    }
}

TEST_CASE("armed while the missing ones of its list are read again: one can be read by its name all the same")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    readsAgain(world);
    world.toApp = [](const auto &message) { return isValue(message) && mavlink_msg_param_value_get_param_index(&message) % 10 == 0 ? 0 : 1; };
    world.vehicle.reads.clear();
    for (int i = 0; i < 100 && world.vehicle.reads.empty(); ++i) {
        world.step();
    }
    REQUIRE(!world.vehicle.reads.empty());
    arms(world, true);
    world.run(1s);
    REQUIRE(world.status().state == State::Outdated);
    std::optional<dh::Params::ReadResult> result;
    world.params.read(1, "P0001", [&](const auto &one) { result = one; });
    world.run(1s);
    REQUIRE(result);
    CHECK(result->param);
}

TEST_CASE("lost while its list is read again, and back armed: the missing ones wait too")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    readsAgain(world);
    const int lists = world.vehicle.lists;
    cut(world, 6s, [&]() { world.vehicle.armed = true; });
    world.vehicle.reads.clear();
    world.run(30s);
    CHECK(world.vehicle.reads.empty());
    CHECK(world.vehicle.lists == lists);
    CHECK(world.status().state == State::Outdated);
    arms(world, false);
    world.run(20s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("the vehicle has started while its list is read again, and is armed: that waits too")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    readsAgain(world);
    world.vehicle.state = MAV_STATE_BOOT;
    world.beat = 0;
    world.run(200ms);
    world.vehicle.state = MAV_STATE_ACTIVE;
    arms(world, true);
    world.run(200ms);
    const int lists = world.vehicle.lists;
    world.run(30s);
    CHECK(world.vehicle.lists == lists);
    CHECK(world.status().state == State::Outdated);
    CHECK(world.status().why.find("armed") != std::string::npos);
    arms(world, false);
    world.run(20s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("another vehicle has come with this id, and it is armed: its list is read when it is disarmed")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool asked : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(asked);
            ParamWorld world(ParamVehicle(autopilot, 50));
            CHECK(world.load().state == State::Complete);
            auto next = other(autopilot, 40);
            next.armed = true;
            replace(world, std::move(next));
            world.beat = 0;
            world.run(20s);
            CHECK(world.vehicle.lists == 0);
            CHECK(world.vehicle.reads.empty());
            CHECK(world.vehicle.names.empty());
            CHECK(world.vehicle.versions <= 5);                 // nor is it asked for ever who it is
            CHECK(world.status().state == State::Outdated);
            CHECK(world.status().why.find("another vehicle") != std::string::npos);
            CHECK(world.status().why.find("armed") != std::string::npos);
            CHECK(world.params.list(1).empty());                // not the one of the vehicle that is gone
            CHECK(world.status().known == 0);
            CHECK(world.status().count == 0);
            dh::Params::WriteResult result;
            world.params.write(1, {{"P0001", 9.f}}, [&](const auto &one) { result = one; });
            world.run(1s);
            REQUIRE(result.size() == 1);
            CHECK(result[0].how == How::NotSent);
            CHECK(result[0].why.find("disarmed") != std::string::npos);
            if (asked) {
                world.params.load(1);                           // that one is read in flight too
            } else {
                arms(world, false);
            }
            world.run(10s);
            CHECK(world.status().state == State::Complete);
            CHECK(world.status().why.empty());
            CHECK(world.right());
            CHECK(world.vehicle.lists == 1);
            CHECK(world.vehicle.sets.empty());
        }
    }
}

TEST_CASE("armed while its list is read again, and written in the same moment: refused, with the reason that will hold")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    readsAgain(world);
    world.vehicle.armed = true;
    world.wire->handler->received(world.vehicle.heartbeat());       // tick() has not seen it yet
    REQUIRE(world.status().state == State::Loading);
    dh::Params::WriteResult result;
    world.params.write(1, {{"P0001", 9.f}}, [&](const auto &one) { result = one; });
    world.run(2s);
    REQUIRE(result.size() == 1);
    CHECK(result[0].how == How::NotSent);
    CHECK(result[0].why.find("disarmed") != std::string::npos);
    CHECK(world.vehicle.sets.empty());
}

TEST_CASE("written while a list is read that somebody has asked for: that one does not wait, armed or not")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    readsAgain(world);
    arms(world, true);
    world.run(1s);
    world.params.load(1);
    world.run(200ms);
    REQUIRE(world.status().state == State::Loading);
    dh::Params::WriteResult result;
    world.params.write(1, {{"P0001", 9.f}}, [&](const auto &one) { result = one; });
    world.run(100ms);
    REQUIRE(result.size() == 1);
    CHECK(result[0].how == How::NotSent);
    CHECK(result[0].why.find("being read") != std::string::npos);
    CHECK(result[0].why.find("armed") == std::string::npos);
}

TEST_CASE("lost while its list waits to be read again, and nothing has come: the status is the one of the list that is there")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        CHECK(world.load().state == State::Complete);
        const auto before = world.status();
        cut(world, 6s, [&]() { world.vehicle.state = MAV_STATE_BOOT; });
        world.run(2s);                                          // the list waits until it has started
        REQUIRE(world.status().state == State::Loading);
        REQUIRE(world.vehicle.lists == 1);
        cut(world, 10s, [&]() {
            const auto status = world.status();
            CHECK(status.state == State::Incomplete);
            CHECK(world.params.list(1).size() == 50);
            CHECK(status.known == 50);
            CHECK(status.count == 50);
            CHECK(status.missing.empty());
            CHECK(status.hash == before.hash);
        });
        world.vehicle.state = MAV_STATE_STANDBY;
        world.run(20s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
    }
}

TEST_CASE("another vehicle comes, armed, while a list is read that somebody has asked for: its own waits until it is disarmed")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 1000));
        CHECK(world.load().state == State::Complete);
        world.params.load(1);
        world.run(300ms);
        REQUIRE(world.status().state == State::Loading);
        auto next = other(autopilot, 40);
        next.armed = true;
        replace(world, std::move(next));
        world.run(20s);
        CHECK(world.vehicle.lists == 0);
        CHECK(world.status().state == State::Outdated);
        CHECK(world.status().why.find("disarmed") != std::string::npos);
        arms(world, false);
        world.run(10s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
    }
}

TEST_CASE("written while its list is read again and it is not armed: it is being read")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    readsAgain(world);
    dh::Params::WriteResult result;
    world.params.write(1, {{"P0001", 9.f}}, [&](const auto &one) { result = one; });
    world.run(100ms);
    REQUIRE(result.size() == 1);
    CHECK(result[0].why.find("being read") != std::string::npos);
}

TEST_CASE("a write waits behind another one, and in the same tick the list turns out to be wrong and the vehicle armed: refused with that reason")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        SwitchWorld world(autopilot);
        int before = 0;
        world.toApp = [&](const auto &message) {                // the answer to the first one, after the word that it is armed
            if (isValue(message) && ::idOf(message) == "P0001" && !world.vehicle.armed) {
                before = int(world.vehicle.sets.size());
                world.vehicle.armed = true;
                world.wire->handler->received(world.vehicle.heartbeat());
            }
            return 1;
        };
        world.write({{"P0001", 9.f}});
        world.write({{"P0002", 9.f}});
        for (int i = 0; i < 50 && world.results.size() < 2; ++i) {
            world.step();
        }
        REQUIRE(world.results.size() == 2);
        CHECK(world.results[0][0].how == How::Written);
        CHECK(world.results[1][0].how == How::NotSent);
        CHECK(world.results[1][0].why.find("disarmed") != std::string::npos);
        CHECK(before == 1);
        world.run(10s);
        CHECK(world.vehicle.sets == std::vector<std::string>{"P0001"});
        CHECK(world.status().state == State::Outdated);
    }
}

TEST_CASE("armed while its list is read again, lost, and back disarmed: nothing of the stopped list counts any more")
{
    ParamWorld world(ParamVehicle(kPx4, 1000));
    readsAgain(world);
    world.run(100ms);
    const int lists = world.vehicle.lists;
    arms(world, true);
    world.run(5s);
    cut(world, 10s, [&]() {
        world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);
        ++world.vehicle.hash;
        world.vehicle.armed = false;
    });
    world.run(20s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(world.status().hash == world.vehicle.hash);
    CHECK(world.vehicle.lists == lists + 1);                    // the old hash is no sign that they change while they are read
}

TEST_CASE("the link is cut again and again before anything of the list has come: that is no try")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    bool comes = false;
    world.toVehicle = [&](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST && !comes ? 0 : 1; };
    world.params.load(1);
    for (int i = 0; i < 5; ++i) {
        world.run(1s);
        cut(world, 6s);
    }
    comes = true;
    world.run(20s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("armed while its list is read again: the status is the one of the list that is there")
{
    for (const bool part : {false, true}) {                     // it was cut meanwhile, and only a part of the new one is there
        CAPTURE(part);
        ParamWorld world(ParamVehicle(kPx4, 1000));
        readsAgain(world);
        const uint32_t hash = world.vehicle.hash;
        if (part) {
            cut(world, 6s);
            REQUIRE(world.status().state == State::Incomplete);
        }
        const auto before = world.status();
        arms(world, true);
        world.run(2s);
        const auto status = world.status();
        REQUIRE(status.state == State::Outdated);
        CHECK(status.known == world.params.list(1).size());
        CHECK(status.count == 1000);
        CHECK(status.hash == hash);
        CHECK(status.known + status.missing.size() == 1000);
        CHECK((!part || status.missing == before.missing));
        // Disarmed, and armed again before anything of the next list has come
        world.toVehicle = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST ? 0 : 1; };
        arms(world, false);
        world.run(500ms);
        CHECK(world.status().state == State::Loading);
        CHECK(world.status().known == 0);
        CHECK(world.status().count == 0);
        CHECK(world.status().missing.empty());
        CHECK_FALSE(world.status().hash);
        arms(world, true);
        world.run(500ms);
        CHECK(world.status().state == State::Outdated);
        CHECK(world.status().known == status.known);
        CHECK(world.status().count == 1000);
        CHECK(world.status().missing == status.missing);
        CHECK(world.status().hash == hash);
        cut(world, 10s, [&]() {
            CHECK(world.status().state == State::Incomplete);
            CHECK(world.status().count == 1000);
            CHECK(world.status().known == world.params.list(1).size());
        });
    }
}

TEST_CASE("armed while a list is read that somebody has asked for: it goes on")
{
    for (const bool before : {false, true}) {                   // asked for in flight, or armed meanwhile
        CAPTURE(before);
        ParamWorld world(ParamVehicle(kArduPilot, 1000));
        readsAgain(world);
        arms(world, before);
        world.run(1s);
        world.params.load(1);
        world.run(300ms);
        arms(world, true);
        world.run(20s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
    }
}

TEST_CASE("the link is cut again and again while one parameter is asked for: what nobody could answer was no try")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    bool comes = false;
    world.toApp = [&](const auto &message) { return isValue(message) && idOf(message) == "P0005" && !comes ? 0 : 1; };
    world.params.load(1);
    for (int i = 0; i < 4; ++i) {
        const size_t before = world.vehicle.reads.size();
        for (int j = 0; j < 100 && world.vehicle.reads.size() < before + 3; ++j) {
            world.step();
        }
        CHECK(world.vehicle.reads.size() == before + 3);
        cut(world, 6s);
    }
    comes = true;
    missingThenAll(world, 20s, 1);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 2);
}

TEST_CASE("the vehicle reboots while the link is cut: its list is read from the beginning")
{
    enum class Case { Short, LongerThanBefore, SaysNoTime };
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const Case which : {Case::Short, Case::LongerThanBefore, Case::SaysNoTime}) {
            CAPTURE(int(autopilot));
            CAPTURE(int(which));
            ParamWorld world(ParamVehicle(autopilot, 1000));
            world.vehicle.sinceBoot = which == Case::LongerThanBefore ? 2000 : 60000;
            world.vehicle.saysTime = which != Case::SaysNoTime;
            world.params.load(1);
            world.run(500ms);
            cut(world, which == Case::LongerThanBefore ? 60s : 6s, [&]() {
                world.vehicle.reboot();
                world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);        // it had come already
            });
            world.run(60s);
            CHECK(world.status().state == State::Complete);
            CHECK(world.right());
            CHECK(world.vehicle.lists == 2);
        }
    }
}

TEST_CASE("the link is cut while something is written, and the vehicle has taken it: read afterwards, not written again")
{
    for (const auto &[autopilot, armed] : {std::pair(kArduPilot, false), {kPx4, false}, {kArduPilot, true}, {kPx4, true}}) {
        CAPTURE(int(autopilot));
        CAPTURE(armed);
        WriteWorld world(autopilot);
        world.vehicle.armed = armed;
        world.toApp = [](const auto &message) { return isValue(message) ? 0 : 1; };
        world.write({{"P0001", 9.f}, {"P0002", 9.f}});
        world.run(300ms);
        REQUIRE(world.vehicle.sets.size() == 1);
        cut(world, 6s);
        REQUIRE(world.results.size() == 1);
        CHECK(world.results[0][0].how == How::Unknown);
        CHECK(world.results[0][1].how == How::NotSent);
        CHECK(world.has("P0001") == Number(1.5f));
        world.toApp = [](const auto &) { return 1; };
        world.run(10s);
        CHECK(world.status().state == (armed ? State::Outdated : State::Complete));
        CHECK(world.right());
        CHECK(world.vehicle.sets.size() == 1);
        CHECK(world.vehicle.lists == (armed ? 1 : 2));      // the whole list has it too
        CHECK(std::count(world.vehicle.names.begin(), world.vehicle.names.end(), "P0001") == (armed ? 1 : 0));
    }
}

TEST_CASE("it stays unknown whether something was written: the list is not called complete")
{
    WriteWorld world(kArduPilot);
    world.vehicle.armed = true;                         // else it is read again by itself: the next test
    world.run(1s);
    world.toApp = [](const auto &message) { return isValue(message) && idOf(message) == "P0001" ? 0 : 1; };
    CHECK(world.written({{"P0001", 9.f}})[0].how == How::Unknown);
    world.run(20s);
    CHECK(world.status().state == State::Outdated);
    CHECK(world.status().why.find("P0001") != std::string::npos);
    world.toApp = [](const auto &) { return 1; };
    world.vehicle.names.clear();
    CHECK(world.load().state == State::Complete);
    world.run(10s);
    CHECK(std::count(world.vehicle.names.begin(), world.vehicle.names.end(), "P0001") == 0);
}

TEST_CASE("it stays unknown whether something was written: the whole list tells, read by itself when the vehicle is disarmed")
{
    for (const bool armed : {false, true}) {
        CAPTURE(armed);
        WriteWorld world(kArduPilot);
        world.vehicle.armed = armed;
        world.run(1s);
        const int lists = world.vehicle.lists;
        world.toApp = [&](const auto &message) {                // its answers do not come, the list does
            return isValue(message) && idOf(message) == "P0001" && mavlink_msg_param_value_get_param_index(&message) == 65535 ? 0 : 1;
        };
        CHECK(world.written({{"P0001", 9.f}})[0].how == How::Unknown);
        std::vector<State> states;
        std::string why;
        world.meanwhile = [&]() {
            if (states.empty() || states.back() != world.status().state) {
                states.push_back(world.status().state);
            }
            why = world.status().state == State::Outdated ? world.status().why : why;
        };
        world.run(20s);
        CHECK(why.find("P0001") != std::string::npos);
        if (armed) {
            CHECK(world.status().state == State::Outdated);
            CHECK(why.find("armed") != std::string::npos);
            CHECK(world.vehicle.lists == lists);
            const size_t asked = world.vehicle.names.size();
            world.run(60s);
            CHECK(world.vehicle.names.size() == asked);         // not for ever
            world.vehicle.armed = false;
            world.run(10s);
        }
        CHECK(states == std::vector{State::Complete, State::Outdated, State::Loading, State::Complete});
        CHECK(world.status().why.empty());
        CHECK(world.vehicle.lists == lists + 1);
        CHECK(world.has("P0001") == Number(9.f));
        CHECK(world.vehicle.sets.size() == 5);                  // nothing is written again
    }
}

TEST_CASE("a value that nobody has asked for: it counts, and is said once")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        WriteWorld world(autopilot);
        std::vector<dh::Params::Changed> changes;
        world.params.onChanged([&](const auto &change) { changes.push_back(change); });
        world.vehicle.table[1].bits = std::bit_cast<uint32_t>(4.f);
        says(world, 1);
        CHECK(world.has("P0001") == Number(4.f));
        world.run(1s);
        REQUIRE(changes.size() == 1);
        CHECK(changes[0].systemId == 1);
        CHECK(changes[0].name == "P0001");
        CHECK(changes[0].before.value.value == Number(1.5f));
        CHECK(changes[0].now.value.value == Number(4.f));
        says(world, 1);                                 // the same again
        CHECK(world.written({{"P0002", 9.f}})[0].how == How::Written);
        world.run(1s);
        world.vehicle.table[0].bits = std::bit_cast<uint32_t>(5.f);
        CHECK(world.load().state == State::Complete);   // the whole list is new
        CHECK(world.has("P0000") == Number(5.f));
        CHECK(changes.size() == 1);
    }
}

TEST_CASE("the link does not take a request: that was no try, and the reason is not the vehicle")
{
    const auto refused = [](const std::string &why) { return why.find("link") != std::string::npos; };
    SUBCASE("for good") {
        ParamWorld world(ParamVehicle(kArduPilot, 50));
        world.wire->takes = false;
        const auto status = world.load();
        CHECK(status.state == State::Incomplete);
        CHECK(refused(status.why));
        CHECK(status.lists == 0);
        std::string why;
        world.params.read(1, "P0001", [&](const auto &result) { why = result.why; });
        world.run(20s);
        CHECK(refused(why));
    }
    SUBCASE("for some time, and then all but the last try get lost") {
        ParamWorld world(ParamVehicle(kArduPilot, 50));
        world.wire->takes = false;
        world.params.load(1);
        std::optional<dh::Params::Param> came;
        world.params.read(1, "P0001", [&](const auto &result) { came = result.param; });
        world.run(5s);
        world.wire->takes = true;
        int lists = 0, reads = 0;
        world.toVehicle = [&](const auto &message) {
            if (message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST) {
                return ++lists < 4 ? 0 : 1;
            }
            return isRead(message) && ++reads < 5 ? 0 : 1;
        };
        world.run(30s);
        CHECK(came);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
    }
}

TEST_CASE("the link refuses now and then: only again and again without a try between is the end")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    CHECK(world.load().state == State::Complete);
    bool came = false;
    int asked = 0;
    world.toVehicle = [&](const auto &message) { return isRead(message) && ++asked < 3 ? 0 : 1; };
    world.params.read(1, "P0001", [&](const auto &result) { came = result.param.has_value(); });
    for (int i = 0; i < 3; ++i) {
        world.wire->takes = false;
        world.run(4s);                                  // refused about three times
        world.wire->takes = true;
        world.run(1500ms);
    }
    CHECK(asked == 3);
    CHECK(came);
}

TEST_CASE("the link refuses the last question: nobody has said that these are all")
{
    ParamWorld world(ParamVehicle(kPx4, 50));
    world.toVehicle = [&](const auto &message) { world.wire->takes = message.msgid != MAVLINK_MSG_ID_PARAM_REQUEST_LIST; return 1; };
    const auto status = world.load();
    CHECK(status.known == 50);
    CHECK(status.state == State::Incomplete);
    CHECK(status.why.find("link") != std::string::npos);
}

TEST_CASE("it is unknown whether something was written, and it is written again: then it is known")
{
    WriteWorld world(kArduPilot);
    world.toApp = [](const auto &message) { return isValue(message) ? 0 : 1; };
    CHECK(world.written({{"P0001", 9.f}})[0].how == How::Unknown);
    world.toApp = [](const auto &) { return 1; };
    world.toVehicle = [](const auto &message) { return isRead(message) ? 0 : 1; };
    CHECK(world.written({{"P0001", 8.f}})[0].how == How::Written);
    int asked = 0;
    world.toVehicle = [&](const auto &message) { asked += isRead(message); return 1; };
    world.run(10s);
    CHECK(asked == 0);
    CHECK(world.right());
}

TEST_CASE("a late old value comes before the vehicle could be asked what was written: it is asked all the same")
{
    WriteWorld world(kArduPilot);
    const auto old = world.vehicle.table[1];
    world.vehicle.armed = true;                         // otherwise the whole list is read
    world.toApp = [](const auto &message) { return isValue(message) ? 0 : 1; };
    world.write({{"P0001", 9.f}});
    world.run(300ms);
    cut(world, 6s);
    world.toApp = [](const auto &) { return 1; };
    world.toVehicle = [&](const auto &message) {         // the last thing that the link takes for a while
        world.wire->takes = world.wire->takes && message.msgid != MAVLINK_MSG_ID_COMMAND_LONG;
        return 1;
    };
    world.run(1s);
    REQUIRE(world.status().state == State::Outdated);
    world.wire->handler->received(Vehicle::bytes(world.vehicle.value(old, 65535, 5)));
    world.run(1s);
    world.wire->takes = true;
    world.toVehicle = [](const auto &) { return 1; };
    world.run(5s);
    CHECK(world.has("P0001") == Number(9.f));
}

TEST_CASE("the list is cut again after it has begun anew: that start of the vehicle is known too")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.params.load(1);
    world.run(500ms);
    cut(world, 6s, [&]() { world.vehicle.reboot(); });
    for (int i = 0; i < 100 && world.vehicle.lists < 2; ++i) {
        world.step();
    }
    world.run(500ms);
    REQUIRE(world.status().state == State::Loading);
    cut(world, 6s);
    missingThenAll(world, 60s, 2);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 3);
}

TEST_CASE("the list is cut, and a parameter changes before it goes on: the new value counts")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.params.load(1);
    world.run(500ms);
    int times = 0;
    world.toApp = [&](const auto &message) { return message.msgid == MAVLINK_MSG_ID_SYSTEM_TIME && ++times == 1 ? 0 : 1; };
    cut(world, 6s);
    world.run(1s);
    REQUIRE(world.status().state == State::Incomplete);     // it does not know yet whether the vehicle has rebooted
    world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);
    says(world, 3);
    missingThenAll(world, 60s, 1);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 2);
}

TEST_CASE("the list is cut twice, and the vehicle reboots in the second one: what it said between does not count")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.params.load(1);
    world.run(500ms);
    cut(world, 6s);
    bool tells = false;
    world.toApp = [&](const auto &message) { return message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION && !tells ? 0 : 1; };
    world.run(1s);
    tells = true;
    cut(world, 6s, [&]() {
        world.vehicle.reboot();
        world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);
    });
    world.run(60s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("the list is cut: the question for the start of the vehicle has all its tries afterwards")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.params.load(1);
    world.run(500ms);
    int times = 0;
    world.toApp = [&](const auto &message) { return message.msgid == MAVLINK_MSG_ID_SYSTEM_TIME && ++times < 5 ? 0 : 1; };
    cut(world, 6s);
    missingThenAll(world, 60s, 1);
    CHECK(times == 5);
    CHECK(world.status().state == State::Complete);
    CHECK(world.vehicle.lists == 2);
}

TEST_CASE("the list is cut, and it cannot be known whether it is the same vehicle: from the beginning")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.vehicle.uid2 = 0;
    world.params.load(1);
    world.run(500ms);
    cut(world, 6s, [&]() { world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f); });
    world.run(60s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 2);
}

TEST_CASE("the list is cut, and the vehicle says only afterwards that it has been on since before the list: first only the missing ones")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.vehicle.saysTime = false;                     // as ArduPilot while it starts
    world.params.load(1);
    world.run(500ms);
    world.vehicle.saysTime = true;
    cut(world, 6s);
    const auto missing = world.status().missing;
    REQUIRE(missing.size() > 100);
    world.vehicle.reads.clear();
    missingThenAll(world, 120s, 1);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 2);
    CHECK(std::vector<uint16_t>(world.vehicle.reads.begin(), world.vehicle.reads.end()) == missing);
}

TEST_CASE("the list is cut, and the vehicle reboots at once, soon after it was switched on: the whole list")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 1000));
        world.vehicle.sinceBoot = 300;
        world.params.load(1);
        world.run(500ms);
        world.vehicle.reboot();
        world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);        // it had come already
        cut(world, 6s);
        world.run(60s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
        CHECK(world.vehicle.lists == 2);
    }
}

TEST_CASE("the list is cut after one has been asked for in vain: it is asked for again")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    bool comes = false;
    world.toApp = [&](const auto &message) { return isValue(message) && idOf(message) == "P0005" && !comes ? 0 : 1; };
    world.toVehicle = [&](const auto &message) {        // the question after it does not arrive
        return isRead(message) && mavlink_msg_param_request_read_get_param_index(&message) < 0 && world.vehicle.reads.size() >= 5 && !comes ? 0 : 1;
    };
    world.params.load(1);
    world.run(10s);
    REQUIRE(world.vehicle.reads.size() == 5);
    REQUIRE(world.status().state == State::Loading);
    cut(world, 6s);
    comes = true;
    missingThenAll(world, 20s, 1);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 2);
}

TEST_CASE("the link is cut when only a few have come: they are not kept, and the one list after it is enough")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.toApp = [](const auto &message) { return isValue(message) && mavlink_msg_param_value_get_param_index(&message) >= 5 ? 0 : 1; };
    world.run(700ms);                                   // after the heartbeat: it is lost before the list is asked for again
    world.params.load(1);
    world.run(200ms);
    cut(world, 10s, [&]() {
        REQUIRE(world.params.list(1).size() == 5);
        world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);
    });
    world.toApp = [](const auto &) { return 1; };
    world.meanwhile = [&]() { CHECK(world.status().state != State::Outdated); };
    world.run(20s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 2);
}

TEST_CASE("the link is cut before anything of the list has come: it is asked for with all tries again")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    int lists = 0;
    world.toVehicle = [&](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST && ++lists < 7 ? 0 : 1; };
    world.params.load(1);
    world.run(7s);
    REQUIRE(lists == 3);
    cut(world, 6s);
    world.run(20s);
    CHECK(lists == 7);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("the link is back while the vehicle still sends the list: nothing is asked for before it has ended")
{
    ParamWorld world(ParamVehicle(kArduPilot, 8000));
    world.params.load(1);
    world.run(500ms);
    cut(world, 5s);
    REQUIRE(world.vehicle.reached() < 7000);
    int early = 0;
    world.toVehicle = [&](const auto &message) { early += isRead(message) && world.vehicle.reached() < 8000; return 1; };
    world.order = [](auto &messages) { std::reverse(messages.begin(), messages.end()); };       // who it is comes last
    world.run(300s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(early == 0);
}

TEST_CASE("the list is cut, and two vehicles with the id come back: it is still being read, and begins again when one is gone")
{
    TwoWorld world;
    world.params.load(1);
    world.run(300ms);
    world.firstSpeaks = false;
    world.run(6s);
    REQUIRE(world.params.status(1).state == State::Incomplete);
    world.firstSpeaks = world.secondSpeaks = true;
    world.run(4s);
    REQUIRE(world.engine.vehicle(1)->twoAddresses);
    CHECK(world.params.status(1).state == State::Loading);
    world.secondSpeaks = false;
    world.run(12s);
    CHECK(world.params.status(1).state == State::Complete);
    CHECK(world.params.list(1).size() == 1500);
    CHECK(world.onlyOne());
}

TEST_CASE("the vehicle is still starting: its list is read when it has started, because it does not say all changes before")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        world.vehicle.state = MAV_STATE_BOOT;
        world.wire->handler->received(world.vehicle.heartbeat());
        world.params.load(1);
        world.run(3s);
        CHECK(world.status().state == State::Loading);
        CHECK_FALSE(world.status().why.empty());
        world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);        // calibrated. The message about it gets lost
        world.vehicle.state = MAV_STATE_STANDBY;
        world.run(5s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
        CHECK(world.vehicle.lists == 1);
    }
}

TEST_CASE("the vehicle does not finish starting: its list is read all the same, and again when it has started")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    world.vehicle.state = MAV_STATE_BOOT;
    world.wire->handler->received(world.vehicle.heartbeat());
    CHECK(world.load(15s).state == State::Complete);    // it may need another parameter to start
    CHECK(world.right());
    CHECK(world.status().why.find("starting") != std::string::npos);        // somebody has to be warned: values may be missing
    std::vector<State> states{State::Complete};
    world.meanwhile = [&]() {
        if (states.back() != world.status().state) {
            states.push_back(world.status().state);
        }
    };
    world.run(20s);
    CHECK(states.size() == 1);
    world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);
    world.vehicle.state = MAV_STATE_STANDBY;
    world.run(5s);
    CHECK(states == std::vector{State::Complete, State::Outdated, State::Loading, State::Complete});
    CHECK(world.right());
    CHECK(world.status().why.empty());
}

TEST_CASE("the vehicle does not finish starting, and one parameter never comes: the reason is that one")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    world.vehicle.state = MAV_STATE_BOOT;
    world.wire->handler->received(world.vehicle.heartbeat());
    world.toApp = [](const auto &message) { return isValue(message) && idOf(message) == "P0005" ? 0 : 1; };
    const auto status = world.load(40s);
    CHECK(status.state == State::Incomplete);
    CHECK(status.why.find("did not come") != std::string::npos);
}

TEST_CASE("the vehicle has started while something is written: that is finished before the list is read again")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    world.vehicle.state = MAV_STATE_BOOT;
    world.wire->handler->received(world.vehicle.heartbeat());
    REQUIRE(world.load(15s).state == State::Complete);
    const int lists = world.vehicle.lists;
    dh::Params::WriteResult result;
    int sent = 0;
    world.toVehicle = [&](const auto &message) { return isSet(message) && ++sent < 3 ? 0 : 1; };
    world.params.write(1, {{"P0001", 9.f}, {"P0002", 9.f}}, [&](const auto &one) { result = one; CHECK(world.vehicle.lists == lists); });
    world.vehicle.state = MAV_STATE_STANDBY;
    bool meanwhile = true;
    world.meanwhile = [&]() { meanwhile = meanwhile && (!result.empty() || world.status().state == State::Complete); };
    world.run(20s);
    CHECK(meanwhile);
    REQUIRE(result.size() == 2);
    CHECK(result[0].how == How::Written);
    CHECK(result[1].how == How::Written);
    CHECK(world.vehicle.lists == lists + 1);
    CHECK(world.right());
}

TEST_CASE("the vehicle starts again so fast that it is never lost: its list is read again")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    CHECK(world.load().state == State::Complete);
    world.vehicle.reboot();
    world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);
    world.vehicle.state = MAV_STATE_BOOT;
    world.run(2s);
    world.vehicle.state = MAV_STATE_STANDBY;
    world.run(5s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("the vehicle was lost while it was starting, and it is not known whether it is the same one: its list is not read by itself")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    world.vehicle.uid2 = 0;
    world.vehicle.state = MAV_STATE_BOOT;
    world.wire->handler->received(world.vehicle.heartbeat());
    REQUIRE(world.load(15s).state == State::Complete);
    const int lists = world.vehicle.lists;
    cut(world, 6s);
    world.vehicle.state = MAV_STATE_STANDBY;
    world.run(20s);
    CHECK(world.status().state == State::Outdated);
    CHECK(world.vehicle.lists == lists);
}

TEST_CASE("the same vehicle comes back armed: its list is read when it is disarmed, and a write before that is refused with the reason")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        world.vehicle.armed = true;
        CHECK(world.load().state == State::Complete);
        cut(world, 6s, [&]() { world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f); });
        const int lists = world.vehicle.lists;
        int sets = 0;
        world.toVehicle = [&](const auto &message) { sets += isSet(message); return 1; };
        world.run(20s);
        CHECK(world.status().state == State::Outdated);
        CHECK(world.status().why.find("lost") != std::string::npos);
        CHECK(world.status().why.find("armed") != std::string::npos);
        dh::Params::WriteResult result;
        world.params.write(1, {{"P0001", 9.f}}, [&](const auto &one) { result = one; });
        world.run(2s);
        REQUIRE(result.size() == 1);
        CHECK(result[0].how == How::NotSent);
        CHECK(result[0].why.find("not written") != std::string::npos);
        CHECK(result[0].why.find("lost") != std::string::npos);
        CHECK(result[0].why.find("disarmed") != std::string::npos);
        CHECK(sets == 0);
        CHECK(world.vehicle.lists == lists);
        world.vehicle.armed = false;
        world.run(10s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.status().why.empty());
        CHECK(world.right());
        CHECK(world.vehicle.lists == lists + 1);
        world.params.write(1, {{"P0001", 9.f}}, [&](const auto &one) { result = one; });
        world.run(2s);
        CHECK(result[0].how == How::Written);
    }
}

TEST_CASE("the vehicle has started and is armed at once: its list is read again only when it is disarmed")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    world.vehicle.state = MAV_STATE_BOOT;
    world.wire->handler->received(world.vehicle.heartbeat());
    REQUIRE(world.load(15s).state == State::Complete);
    const int lists = world.vehicle.lists;
    world.vehicle.state = MAV_STATE_ACTIVE;
    world.vehicle.armed = true;
    world.run(20s);
    CHECK(world.status().state == State::Outdated);
    CHECK(world.status().why.find("armed") != std::string::npos);
    CHECK(world.vehicle.lists == lists);
    world.vehicle.armed = false;
    world.run(10s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.vehicle.lists == lists + 1);
}

TEST_CASE("it is back armed, and never answers what was written: it is not asked for ever, and the list is read when it is disarmed")
{
    WriteWorld world(kArduPilot);
    world.vehicle.armed = true;
    world.toApp = [](const auto &message) { return isValue(message) && idOf(message) == "P0001" ? 0 : 1; };
    world.write({{"P0001", 9.f}});
    world.run(300ms);
    cut(world, 6s);
    world.vehicle.names.clear();
    world.run(120s);
    const auto asked = std::count(world.vehicle.names.begin(), world.vehicle.names.end(), "P0001");
    CHECK(asked >= 1);
    CHECK(asked <= 5);
    CHECK(world.status().state == State::Outdated);
    CHECK(world.status().why.find("armed") != std::string::npos);
    world.toApp = [](const auto &) { return 1; };
    world.vehicle.armed = false;
    world.run(10s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("the vehicle was lost while it was starting, and is back armed: its list is read only when it is disarmed")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    world.vehicle.state = MAV_STATE_BOOT;
    world.wire->handler->received(world.vehicle.heartbeat());
    REQUIRE(world.load(15s).state == State::Complete);
    const int lists = world.vehicle.lists;
    cut(world, 6s, [&]() {
        world.vehicle.state = MAV_STATE_ACTIVE;
        world.vehicle.armed = true;
    });
    world.run(20s);
    CHECK(world.status().state == State::Outdated);
    CHECK(world.vehicle.lists == lists);
    world.vehicle.armed = false;
    world.run(10s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.vehicle.lists == lists + 1);
}

TEST_CASE("the link is cut again and again while the list is read: from the third time on the status says it, also while it is read (#192)")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 1000));
        const auto says = [&]() { return world.status().why.find("cut again and again") != std::string::npos; };
        world.params.load(1);
        for (int cuts = 0; cuts < 6; ++cuts) {
            CAPTURE(cuts);
            int loading = 0, said = 0;
            for (int i = 0; i < 8; ++i) {
                world.step();
                if (world.status().state == State::Loading) {
                    ++loading;
                    said += says();
                }
            }
            CHECK(loading > 0);                         // the reading goes on
            CHECK(said == (cuts >= 3 ? loading : 0));
            cut(world, 6s);
            CHECK(world.status().state == State::Incomplete);
            CHECK(world.status().why.find("lost") != std::string::npos);
            CHECK(says() == (cuts + 1 >= 3));
        }
        world.run(120s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.status().why.empty());
        CHECK(world.right());
        // It has been finished: the next cut is the first one again
        world.params.load(1);
        world.run(500ms);
        cut(world, 6s);
        CHECK(world.status().state == State::Incomplete);
        CHECK_FALSE(says());
    }
}

TEST_CASE("the link is cut again before the vehicle has said who it is: that is one more time (#192)")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    world.params.load(1);
    world.run(500ms);
    cut(world, 6s);
    world.toApp = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_HEARTBEAT ? 1 : 0; };
    for (int i = 0; i < 2; ++i) {
        CHECK(world.status().why.find("cut again and again") == std::string::npos);
        world.run(1s);
        REQUIRE_FALSE(world.engine.vehicle(1)->lost);
        cut(world, 6s);
    }
    CHECK(world.status().state == State::Incomplete);
    CHECK(world.status().why.find("lost") != std::string::npos);
    CHECK(world.status().why.find("cut again and again") != std::string::npos);
}

TEST_CASE("one long cut is one, and load() counts from the beginning (#192)")
{
    ParamWorld world(ParamVehicle(kArduPilot, 1000));
    const auto says = [&]() { return world.status().why.find("cut again and again") != std::string::npos; };
    world.params.load(1);
    world.run(500ms);
    cut(world, 60s);
    CHECK_FALSE(says());
    for (int i = 0; i < 2; ++i) {
        world.run(800ms);
        cut(world, 6s);
    }
    CHECK(says());
    world.params.load(1);
    CHECK(world.status().why.empty());
    world.run(500ms);
    CHECK(world.status().state == State::Loading);
    CHECK_FALSE(says());
    cut(world, 6s);
    CHECK(world.status().state == State::Incomplete);
    CHECK_FALSE(says());
}

namespace {
/// load() of a list that was complete, until some of it has come
void loadsAPart(ParamWorld &world)
{
    REQUIRE(world.load().state == State::Complete);
    CHECK(world.status().whole);
    world.params.load(1);
    for (int i = 0; i < 100 && world.status().known < 300; ++i) {
        world.step();
    }
    REQUIRE(world.status().state == State::Loading);
    REQUIRE(world.status().known < 900);
}
} // namespace

TEST_CASE("cut while a whole list is read again: it stays, with the values that have come (#194)")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 1000));
        REQUIRE(world.load().state == State::Complete);
        world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);        // of these two nobody has heard
        world.vehicle.table[990].bits = std::bit_cast<uint32_t>(88.f);
        const auto old = world.params.list(1).at("P0990").value.value;
        loadsAPart(world);
        CHECK(world.params.list(1).size() == 1000);
        cut(world, 6s);
        const auto status = world.status();
        CHECK(status.state == State::Incomplete);
        CHECK(status.whole);
        CHECK(status.why.find("lost") != std::string::npos);
        CHECK(status.known == 1000);
        CHECK(status.count == 1000);
        CHECK(status.missing.empty());
        const auto list = world.params.list(1);
        CHECK(list.size() == 1000);
        CHECK(list.at("P0003").value.value == std::variant<int64_t, float>(77.f));
        dh::Params::WriteResult result;
        world.params.write(1, {{"P0001", 9.f}}, [&](const auto &one) { result = one; });
        world.step();
        REQUIRE(result.size() == 1);
        CHECK(result[0].how == How::NotSent);
        world.run(60s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.status().whole);
        CHECK(world.right());
        CHECK_FALSE(world.params.list(1).at("P0990").value.value == old);
        CHECK(world.vehicle.sets.empty());
    }
}

TEST_CASE("the first list is cut: what has come can be seen then, and the status says that it is a part (#194)")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 1000));
        world.params.load(1);
        world.run(500ms);
        CHECK(world.status().known > 0);
        CHECK(world.params.list(1).empty());                    // not before it has ended
        CHECK_FALSE(world.status().whole);
        cut(world, 6s);
        CHECK(world.status().state == State::Incomplete);
        CHECK_FALSE(world.status().whole);
        CHECK(world.params.list(1).size() == world.status().known);
        CHECK(world.params.list(1).size() + world.status().missing.size() == 1000);
        world.run(60s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.status().whole);
    }
}

TEST_CASE("cut while a whole list is read again, and it is back with another firmware: the old list is gone (#194)")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool armed : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(armed);
            ParamWorld world(ParamVehicle(autopilot, 1000));
            loadsAPart(world);
            cut(world, 6s, [&]() {
                CHECK(world.params.list(1).size() == 1000);
                world.vehicle.firmware += 1;
                world.vehicle.table.erase(world.vehicle.table.begin() + 500);     // a name that the new one does not have
                world.vehicle.hash += 1;
                world.vehicle.armed = armed;
            });
            bool gone = false;
            for (int i = 0; i < 600; ++i) {
                world.step();
                const auto list = world.params.list(1);
                gone = gone || list.empty();
                CHECK_FALSE((gone && list.contains("P0500")));
            }
            CHECK(gone);
            CHECK(world.status().state == State::Complete);
            CHECK(world.right());
        }
    }
}

TEST_CASE("a whole list, and the vehicle is back with another firmware, armed: the old list is gone at once (#194)")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 1000));
        REQUIRE(world.load().state == State::Complete);
        cut(world, 6s, [&]() {
            CHECK(world.params.list(1).size() == 1000);         // nobody knows yet
            world.vehicle.firmware += 1;
            world.vehicle.armed = true;
        });
        world.run(10s);
        CHECK(world.status().state == State::Outdated);
        CHECK(world.status().why.find("armed") != std::string::npos);
        CHECK(world.params.list(1).empty());
        CHECK(world.status().known == 0);
        CHECK(world.status().count == 0);
        CHECK(world.status().missing.empty());
        CHECK_FALSE(world.status().hash);
        arms(world, false);
        world.run(20s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
    }
}

TEST_CASE("a whole list, and nobody knows whether the vehicle that is back is the same one: its part does not go into the old list (#194)")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool says : {false, true}) {                 // who it is, when the list is read
            CAPTURE(int(autopilot));
            CAPTURE(says);
            ParamWorld world(ParamVehicle(autopilot, 1000));
            REQUIRE(world.load().state == State::Complete);
            cut(world, 6s);
            const auto silent = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION ? 0 : 1; };
            world.toApp = silent;
            world.run(500ms);
            REQUIRE(world.status().state == State::Outdated);
            CHECK(world.status().whole);
            world.params.load(1);
            world.run(200ms);
            if (says) {
                world.toApp = [](const auto &) { return 1; };
            }
            for (int i = 0; i < 100 && world.status().known < 600; ++i) {
                world.step();
            }
            REQUIRE(world.status().known < 1000);
            cut(world, 6s);
            CHECK(world.status().state == State::Incomplete);
            CHECK(world.status().whole == says);
            CHECK((world.params.list(1).size() == 1000) == says);
            CHECK(world.status().known == world.params.list(1).size());
        }
    }
}

namespace {
/// Its list was complete, it was lost in flight, and is back armed: the list is Outdated. Then no list may be asked for
struct InFlight : ParamWorld
{
    int lists = 0, sets = 0;
    std::optional<dh::Params::WriteResult> result;

    explicit InFlight(uint8_t autopilot, const std::function<void(InFlight &)> &midway = {}, std::chrono::seconds back = 5s, dh::Params::Config config = {})
        : ParamWorld(ParamVehicle(autopilot, 50), config)
    {
        vehicle.armed = true;
        CHECK(load().state == State::Complete);
        cut(*this, 6s, [&]() {
            if (midway) {
                midway(*this);
            }
        });
        lists = vehicle.lists;
        toVehicle = [this](const auto &message) { sets += isSet(message); return 1; };
        run(back);
        vehicle.names.clear();
    }
    dh::Params::Written write(float value, std::optional<float> shown, const std::string &name = "P0001")
    {
        dh::Params::Change change{name, value};
        if (shown) {
            change.shown = *shown;
        }
        result.reset();
        params.write(1, {change}, [this](const auto &one) { result = one; });
        for (int i = 0; i < 400 && !result; ++i) {
            step();
        }
        REQUIRE(result);
        REQUIRE(result->size() == 1);
        return result->front();
    }
    float has(size_t at) const { return std::bit_cast<float>(vehicle.table[at].bits); }
    float listed(const std::string &name) const { return std::get<float>(params.list(1).at(name).value.value); }
    void staysOutdated()
    {
        CHECK(status().state == State::Outdated);
        CHECK(status().why.find("disarmed") != std::string::npos);
        CHECK(vehicle.lists == lists);
        CHECK(vehicle.reads.empty());
    }
};
} // namespace

TEST_CASE("in flight, after the link was lost: one parameter is read, and written when it is the one that was shown")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        InFlight world(autopilot);
        REQUIRE(world.status().state == State::Outdated);
        const auto one = world.write(9.f, 1.5f);
        CHECK(one.how == How::Written);
        CHECK(world.has(1) == 9.f);
        CHECK(world.listed("P0001") == 9.f);
        CHECK(world.sets == 1);
        CHECK(std::set<std::string>(world.vehicle.names.begin(), world.vehicle.names.end()) == std::set<std::string>{"P0001"});
        world.staysOutdated();
        CHECK(world.write(10.f, 9.f).how == How::Written);      // and the next step of the tuning at once
        CHECK(world.has(1) == 10.f);
        world.staysOutdated();
        arms(world, false);
        world.run(20s);
        CHECK(world.status().state == State::Complete);
        CHECK(world.right());
    }
}

TEST_CASE("fewer attempts (the app waits only 15 s for one change): the longest one ends in time, in flight and for a parameter that is not listed")
{
    dh::Params::Config config;
    config.mostWrites = 3;
    config.mostWriteReads = 3;
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        InFlight world(autopilot, {}, 5s, config);
        int sent = 0, read = 0;
        world.toVehicle = [&](const auto &message) { sent += isSet(message); read += isRead(message); return isSet(message) ? 0 : 1; };
        world.toApp = [&](const auto &message) { return !isValue(message) || (sent == 0 && read == 3) ? 1 : 0; };     // only the last answer before the write
        const auto began = world.now;
        const auto one = world.write(9.f, 1.5f);
        CHECK(one.how == How::Unknown);
        CHECK(sent == 3);
        CHECK(world.now - began > 11s);
        CHECK(world.now - began < 14s);
    }
    ParamWorld world(ParamVehicle(kPx4, 50), config);
    REQUIRE(world.load().state == State::Complete);
    world.toVehicle = [](const auto &message) { return isRead(message) ? 0 : 1; };
    std::optional<dh::Params::WriteResult> result;
    const auto began = world.now;
    world.params.write(1, {{"NOT_LISTED", 9.f, {}}}, [&](const auto &one) { result = one; });
    while (!result && world.now - began < 20s) {
        world.step();
    }
    REQUIRE(result);
    CHECK(result->front().how == How::NotSent);
    CHECK(world.now - began < 5s);
}

TEST_CASE("fewer attempts: what is read before a write (the value, and when the vehicle has started) is asked for as often as that says, not as often as a reading")
{
    dh::Params::Config config;
    config.mostWriteReads = 3;                  // mostReads stays 5
    const auto isTimeAsked = [](const mavlink_message_t &message) {
        return message.msgid == MAVLINK_MSG_ID_COMMAND_LONG && mavlink_msg_command_long_get_command(&message) == MAV_CMD_REQUEST_MESSAGE
            && int(mavlink_msg_command_long_get_param1(&message)) == MAVLINK_MSG_ID_SYSTEM_TIME;
    };
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool time : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(time);
            InFlight world(autopilot, {}, 5s, config);
            int asked = 0;
            world.toVehicle = [&](const auto &message) {
                const bool lost = time ? isTimeAsked(message) : isRead(message);
                asked += lost;
                return lost ? 0 : 1;
            };
            const auto one = world.write(9.f, 1.5f);
            CHECK(one.how == How::NotSent);
            CHECK_FALSE(one.why.empty());
            CHECK(world.sets == 0);
            CHECK(asked == 3);
        }
    }
}

TEST_CASE("in flight, after the link was lost: the vehicle has another value than the one shown: not written, and the new one is in the list")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        InFlight world(autopilot, [](InFlight &one) { one.vehicle.table[1].bits = std::bit_cast<uint32_t>(4.f); });
        std::vector<dh::Params::Changed> changes;
        world.params.onChanged([&](const auto &change) { changes.push_back(change); });
        const auto one = world.write(9.f, 1.5f);
        CHECK(one.how == How::NotSent);
        CHECK(one.why.find("another value") != std::string::npos);
        CHECK(world.sets == 0);
        CHECK(world.has(1) == 4.f);
        CHECK(world.listed("P0001") == 4.f);
        REQUIRE(changes.size() == 1);
        CHECK(changes[0].name == "P0001");
        world.staysOutdated();
        CHECK(world.write(9.f, 4.f).how == How::Written);       // now it has been seen
        CHECK(world.has(1) == 9.f);
    }
}

TEST_CASE("in flight, after the link was lost: no answer to the reading, no such parameter any more, or no shown value: nothing is sent")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        InFlight world(autopilot);
        world.toApp = [](const auto &message) { return isValue(message) ? 0 : 1; };
        auto one = world.write(9.f, 1.5f);
        CHECK(one.how == How::NotSent);
        CHECK(one.why.find("does not answer") != std::string::npos);
        world.toApp = [](const auto &) { return 1; };
        CHECK(world.write(9.f, {}).why.find("disarmed") != std::string::npos);
        one = world.write(9.f, 1.f, "NOT_THERE");
        CHECK(one.how == How::NotSent);
        CHECK(one.why.find("no such parameter") != std::string::npos);
        world.vehicle.table[1].name = "GONE";
        one = world.write(9.f, 1.5f);
        CHECK(one.how == How::NotSent);
        CHECK(one.why.find("no such parameter") != std::string::npos);
        CHECK(world.sets == 0);
        world.staysOutdated();
    }
}

TEST_CASE("in flight, after the link was lost: the vehicle has started since, or does not say when it did: nothing is sent")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool says : {true, false}) {
            CAPTURE(int(autopilot));
            CAPTURE(says);
            InFlight world(autopilot, [&](InFlight &one) {
                if (says) {
                    one.vehicle.reboot();
                }
                one.vehicle.saysTime = says;
            });
            const auto one = world.write(9.f, 1.5f);
            CHECK(one.how == How::NotSent);
            CHECK(one.why.find("started") != std::string::npos);
            CHECK(world.sets == 0);
            world.staysOutdated();
        }
    }
}

TEST_CASE("in flight, after the link was lost: another vehicle, or one that does not say who it is: nothing is sent")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const int uid : {0, 8}) {
            CAPTURE(int(autopilot));
            CAPTURE(uid);
            InFlight world(autopilot, [&](InFlight &one) { one.vehicle.uid2 = uint8_t(uid); }, 20s);
            CHECK(world.write(9.f, 1.5f).how == How::NotSent);
            CHECK(world.sets == 0);
            CHECK(world.has(1) == 1.5f);
        }
    }
}

TEST_CASE("in flight, after the link was lost: more than one, or not armed: as before, only a list that is right")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        InFlight world(autopilot);
        dh::Params::WriteResult result;
        world.params.write(1, {{"P0001", 9.f, 1.5f}, {"P0002", 9.f, 2.5f}}, [&](const auto &all) { result = all; });
        world.run(2s);
        REQUIRE(result.size() == 2);
        CHECK(result[0].how == How::NotSent);
        CHECK(result[1].how == How::NotSent);
        CHECK(world.sets == 0);
        arms(world, false);
        world.run(200ms);
        CHECK(world.write(9.f, 1.5f).how == How::NotSent);      // the list is being read
        CHECK(world.sets == 0);
    }
}

TEST_CASE("in flight, after the link was lost: lost again while it is read or written: never sent again by itself")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool sent : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(sent);
            InFlight world(autopilot);
            world.toApp = [&](const auto &message) { return isValue(message) && (!sent || world.sets > 0) ? 0 : 1; };
            std::optional<dh::Params::WriteResult> result;
            world.params.write(1, {{"P0001", 9.f, 1.5f}}, [&](const auto &all) { result = all; });
            world.run(500ms);
            CHECK(world.sets == int(sent));
            world.toApp = [](const auto &) { return 1; };
            const int sets = world.sets;
            cut(world, 6s);
            world.run(10s);
            REQUIRE(result);
            CHECK(result->front().how == (sent ? How::Unknown : How::NotSent));
            CHECK(world.sets == sets);
        }
    }
}

TEST_CASE("a list that is right, and the value that was shown is another one: not written")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        CHECK(world.load().state == State::Complete);
        dh::Params::WriteResult result;
        world.params.write(1, {{"P0001", 9.f, 3.f}}, [&](const auto &all) { result = all; });
        world.run(2s);
        REQUIRE(result.size() == 1);
        CHECK(result[0].how == How::NotSent);
        CHECK(result[0].why.find("another value") != std::string::npos);
        CHECK(world.vehicle.sets.empty());
        world.params.write(1, {{"P0001", 9.f, 1.5f}}, [&](const auto &all) { result = all; });
        world.run(2s);
        CHECK(result[0].how == How::Written);
    }
}

TEST_CASE("the value that was shown is a whole number, and the parameter a float: the same value")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        InFlight world(autopilot, [](InFlight &one) { one.vehicle.table[1].bits = std::bit_cast<uint32_t>(4.f); });
        CHECK(world.write(9.f, 1.5f).how == How::NotSent);
        dh::Params::WriteResult result;
        world.params.write(1, {{"P0001", 9.f, int64_t(4)}}, [&](const auto &all) { result = all; });
        world.run(2s);
        REQUIRE(result.size() == 1);
        CHECK(result[0].how == How::Written);
    }
}

TEST_CASE("only while it is disarmed: armed before anything is sent, nothing is sent")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        CHECK(world.load().state == State::Complete);
        arms(world, true);
        world.run(200ms);
        dh::Params::WriteResult result;
        world.params.write(1, {{"P0001", 9.f}, {"P0002", 9.f}}, [&](const auto &all) { result = all; }, dh::Params::When::OnlyDisarmed);
        world.run(2s);
        REQUIRE(result.size() == 2);
        CHECK(result[0].how == How::NotSent);
        CHECK(result[0].why.find("armed") != std::string::npos);
        CHECK(result[1].how == How::NotSent);
        CHECK(world.vehicle.sets.empty());
        world.params.write(1, {{"P0001", 9.f}}, [&](const auto &all) { result = all; });       // else as before
        world.run(2s);
        CHECK(result[0].how == How::Written);
    }
}

TEST_CASE("only while it is disarmed: armed while the answer is awaited, it is read and not sent again")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool taken : {true, false}) {
            CAPTURE(int(autopilot));
            CAPTURE(taken);
            ParamWorld world(ParamVehicle(autopilot, 50));
            CHECK(world.load().state == State::Complete);
            int sets = 0;
            world.toVehicle = [&](const auto &message) { return isSet(message) ? (++sets, int(taken)) : 1; };
            world.toApp = [](const auto &message) { return isValue(message) ? 0 : 1; };
            std::optional<dh::Params::WriteResult> result;
            world.params.write(1, {{"P0001", 9.f}, {"P0002", 9.f}}, [&](const auto &all) { result = all; }, dh::Params::When::OnlyDisarmed);
            world.run(500ms);
            REQUIRE(sets == 1);
            arms(world, true);
            world.toApp = [](const auto &) { return 1; };
            world.run(10s);
            CHECK(sets == 1);
            REQUIRE(result);
            CHECK(result->at(0).how == (taken ? How::Written : How::OldValue));
            CHECK(result->at(1).how == How::NotSent);
        }
    }
}

TEST_CASE("only while it is disarmed: armed between two of them, the second is not sent")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        CHECK(world.load().state == State::Complete);
        world.toVehicle = [&](const auto &message) {
            if (isSet(message)) {
                world.wire->handler->received([&]() { world.vehicle.armed = true; return world.vehicle.heartbeat(); }());
            }
            return 1;
        };
        std::optional<dh::Params::WriteResult> result;
        world.params.write(1, {{"P0001", 9.f}, {"P0002", 9.f}}, [&](const auto &all) { result = all; }, dh::Params::When::OnlyDisarmed);
        world.run(10s);
        REQUIRE(result);
        CHECK(result->at(0).how == How::Written);
        CHECK(result->at(1).how == How::NotSent);
        CHECK(result->at(1).why.find("armed") != std::string::npos);
        CHECK(world.vehicle.sets.size() == 1);
    }
}

TEST_CASE("one parameter of the list")
{
    ParamWorld world(ParamVehicle(kArduPilot, 50));
    CHECK_FALSE(world.params.param(1, "P0001"));
    CHECK(world.load().state == State::Complete);
    REQUIRE(world.params.param(1, "P0001"));
    CHECK(std::get<float>(world.params.param(1, "P0001")->value.value) == 1.5f);
    CHECK_FALSE(world.params.param(1, "NOT_THERE"));
    CHECK_FALSE(world.params.param(2, "P0001"));
}

TEST_CASE("every state is said once, also one that lasts for a single tick")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        std::vector<dh::Params::StateChange> said;
        world.params.onState([&](const auto &one) { said.push_back(one); });
        CHECK(world.load().state == State::Complete);
        world.run(5s);
        REQUIRE(said.size() == 2);
        CHECK(said[0].state == State::Loading);
        CHECK(said[1].state == State::Complete);
        said.clear();
        cut(world, 6s);
        world.vehicle.table[3].bits = std::bit_cast<uint32_t>(77.f);
        world.vehicle.hash++;
        world.run(20s);
        CHECK(world.status().state == State::Complete);
        std::vector<State> states;
        for (size_t i = 0; i < said.size(); ++i) {
            CHECK(said[i].systemId == 1);
            CHECK((i == 0 || said[i].state != said[i - 1].state || said[i].why != said[i - 1].why));
            if (states.empty() || states.back() != said[i].state) {
                states.push_back(said[i].state);
            }
        }
        CHECK(states == std::vector<State>{State::Outdated, State::Loading, State::Complete});
    }
}

TEST_CASE("only while it is disarmed: the last heartbeat is old, and it may be armed: nothing is sent")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        CHECK(world.load().state == State::Complete);
        world.beat = 0;
        world.step();
        world.beats = false;
        world.run(3100ms);                      // not lost yet
        REQUIRE_FALSE(world.engine.vehicle(1)->lost);
        dh::Params::WriteResult result;
        world.params.write(1, {{"P0001", 9.f}}, [&](const auto &all) { result = all; }, dh::Params::When::OnlyDisarmed);
        world.run(200ms);
        REQUIRE(result.size() == 1);
        CHECK(result[0].how == How::NotSent);
        CHECK(result[0].why.find("heartbeat") != std::string::npos);
        CHECK(world.vehicle.sets.empty());
    }
}

TEST_CASE("every reason has a code: of a list, of a reading and of a write")
{
    using Reason = dh::Params::Reason;
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        std::vector<dh::Params::StateChange> said;
        world.params.onState([&](const auto &one) { said.push_back(one); });
        const auto write = [&](const std::string &name, dh::Params::When when = dh::Params::When::Always) {
            std::optional<dh::Params::WriteResult> result;
            world.params.write(1, {{name, 9.f, 1.5f}}, [&](const auto &all) { result = all; }, when);
            for (int i = 0; i < 400 && !result; ++i) {
                world.step();
            }
            REQUIRE(result);
            CHECK(result->front().why.empty() == (result->front().why.reason == Reason::None));
            return result->front().why.reason;
        };
        const auto read = [&](const std::string &name) {
            std::optional<dh::Params::ReadResult> result;
            world.params.read(1, name, [&](const auto &one) { result = one; });
            for (int i = 0; i < 400 && !result; ++i) {
                world.step();
            }
            REQUIRE(result);
            return result->why.reason;
        };
        CHECK(write("P0001") == Reason::NotRead);
        world.params.load(1);
        CHECK(write("P0001") == Reason::BeingRead);
        CHECK(world.load().state == State::Complete);
        CHECK(write("NOT_THERE") == Reason::NoSuchParameter);
        CHECK(read("NOT_THERE") == Reason::NoSuchParameter);
        CHECK(read("") == Reason::WrongName);
        CHECK(write("P0002") == Reason::OtherThanShown);
        world.vehicle.refuses["P0001"] = MAV_PARAM_ERROR_READ_ONLY;
        CHECK(write("P0001") == Reason::ReadOnly);
        world.vehicle.refuses.clear();
        arms(world, true);
        world.run(200ms);
        CHECK(write("P0001", dh::Params::When::OnlyDisarmed) == Reason::Armed);
        CHECK(write("P0001") == Reason::None);
        cut(world, 6s);
        world.run(5s);
        CHECK(world.status().why.reason == Reason::WasLost);    // and not only that it is armed
        world.vehicle.answers = false;
        CHECK(read("P0002") == Reason::NoAnswer);
        world.params.load(1);
        world.run(60s);
        CHECK(world.status().state == State::Incomplete);
        CHECK(world.status().why.reason == Reason::NoAnswer);
        for (const auto &one : said) {
            CAPTURE(std::string(one.why));
            CHECK(one.why.empty() == (one.why.reason == Reason::None));
            CHECK((one.state != State::Incomplete && one.state != State::Outdated) == one.why.empty());
        }
    }
}

namespace {
bool isVersion(const mavlink_message_t &message) { return message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION; }
} // namespace

TEST_CASE("in flight, after the link was lost: the first five answers to who it is are lost, the sixth comes: the parameter is written and read back")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        int lost = 0;
        InFlight world(autopilot, {}, 0s);
        world.toApp = [&](const auto &message) { return isVersion(message) && ++lost <= 5 ? 0 : 1; };
        world.run(8s);
        CHECK(lost == 5);                                       // as often as before, and as fast
        CHECK(world.write(9.f, 1.5f).how == How::NotSent);      // it may be another vehicle
        CHECK(world.sets == 0);
        world.run(20s);
        CHECK(lost == 6);
        const auto one = world.write(9.f, 1.5f);
        CAPTURE(std::string(one.why));
        CHECK(one.how == How::Written);
        CHECK(world.has(1) == 9.f);
        std::optional<dh::Params::ReadResult> read;
        world.params.read(1, "P0001", [&](const auto &result) { read = result; });
        world.run(1s);
        REQUIRE(read);
        REQUIRE(read->param);
        CHECK(std::get<float>(read->param->value.value) == 9.f);
        world.staysOutdated();
    }
}

TEST_CASE("a vehicle that does not say who it is, is asked five times, and then for ever, but seldom")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        InFlight world(autopilot, {}, 0s);
        world.toApp = [](const auto &message) { return isVersion(message) ? 0 : 1; };
        const int before = world.vehicle.versions;
        world.run(8s);
        CHECK(world.vehicle.versions - before == 5);
        world.run(120s);
        CHECK(world.vehicle.versions - before >= 5 + 10);
        CHECK(world.vehicle.versions - before <= 5 + 13);
        world.toApp = [](const auto &) { return 1; };
        world.run(15s);
        const int answered = world.vehicle.versions;
        world.run(60s);
        CHECK(world.vehicle.versions == answered);              // and no more, once it has said so
    }
}

namespace {
/// A whole list, read again in vain: one parameter does not come. It is idle then, and Incomplete
struct Again : ParamWorld
{
    std::optional<dh::Params::WriteResult> result;
    bool silent = true;                         ///< about P0003

    explicit Again(uint8_t autopilot) : ParamWorld(ParamVehicle(autopilot, 50))
    {
        CHECK(load().state == State::Complete);
        toApp = [this](const auto &message) { return silent && message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "P0003" ? 0 : 1; };
        CHECK(load().state == State::Incomplete);
        CHECK(status().whole);
    }
    dh::Params::WriteResult write(std::vector<dh::Params::Change> changes)
    {
        result.reset();
        params.write(1, std::move(changes), [this](const auto &one) { result = one; });
        for (int i = 0; i < 400 && !result; ++i) {
            step();
        }
        REQUIRE(result);
        return *result;
    }
};
} // namespace

TEST_CASE("a whole list that could not be read again: one parameter is read, and written when it is the one that was shown")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool armed : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(armed);
            Again world(autopilot);
            arms(world, armed);
            world.run(200ms);
            const int lists = world.vehicle.lists;
            world.vehicle.table[2].bits = std::bit_cast<uint32_t>(77.f);        // and nobody has heard it
            auto one = world.write({{"P0001", 9.f, 1.5f}}).front();
            CAPTURE(std::string(one.why));
            CHECK(one.how == How::Written);
            CHECK(std::bit_cast<float>(world.vehicle.table[1].bits) == 9.f);
            one = world.write({{"P0002", 9.f, 2.5f}}).front();
            CHECK(one.how == How::NotSent);
            CHECK(one.why.reason == dh::Params::Reason::OtherThanShown);
            CHECK(std::get<float>(world.params.list(1).at("P0002").value.value) == 77.f);
            CHECK(world.write({{"P0001", 10.f}}).front().how == How::NotSent);  // nobody has said which value was seen
            CHECK(world.write({{"P0001", 10.f, 9.f}, {"P0002", 9.f, 77.f}}).front().how == How::NotSent);
            CHECK(world.write({{"P0003", 9.f, 3.5f}}).front().how == How::NotSent);     // it still does not come
            CHECK(world.vehicle.sets == std::vector<std::string>{"P0001"});
            CHECK(world.vehicle.lists == lists);
            CHECK(world.status().state == State::Incomplete);
        }
    }
}

TEST_CASE("a part of a list: nothing is written")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        world.toApp = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "P0003" ? 0 : 1; };
        CHECK(world.load().state == State::Incomplete);
        CHECK_FALSE(world.status().whole);
        dh::Params::WriteResult result;
        world.params.write(1, {{"P0001", 9.f, 1.5f}}, [&](const auto &all) { result = all; });
        world.run(3s);
        REQUIRE(result.size() == 1);
        CHECK(result[0].how == How::NotSent);
        CHECK(world.vehicle.sets.empty());
    }
}

TEST_CASE("the first answers to who it is are lost while the list is read: it is known later, and so also after the link was lost in flight")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 50));
        world.vehicle.armed = true;
        int lost = 0;
        world.toApp = [&](const auto &message) { return isVersion(message) && ++lost <= 5 ? 0 : 1; };
        CHECK(world.load().state == State::Complete);
        world.run(30s);
        CHECK(lost == 6);
        cut(world, 6s);
        world.run(5s);
        std::optional<dh::Params::WriteResult> result;
        world.params.write(1, {{"P0001", 9.f, 1.5f}}, [&](const auto &one) { result = one; });
        world.run(3s);
        REQUIRE(result);
        CHECK(result->front().how == How::Written);
    }
}

TEST_CASE("a whole list that could not be read again: the status names those that did not come")
{
    using Names = std::set<std::string>;
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        CAPTURE(int(autopilot));
        Again world(autopilot);
        CHECK(world.status().old == Names{"P0003"});
        CHECK(world.status().why.reason == dh::Params::Reason::SomeMissing);
        world.silent = false;
        world.params.read(1, "P0003", [](const auto &) {});
        world.run(1s);
        CHECK(world.status().old.empty());                      // it has come after all
        CHECK(world.load().state == State::Complete);
        CHECK(world.status().old.empty());
        world.toApp = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE ? 0 : 1; };
        CHECK(world.load().state == State::Incomplete);
        CHECK(world.status().old.size() == 50);                 // nothing came
    }
}

TEST_CASE("a list of a vehicle that is perhaps not the one that is back: the values of the two are never together in it")
{
    for (const uint8_t autopilot : {kArduPilot, kPx4}) {
        for (const bool whole : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(whole);
            ParamWorld world(ParamVehicle(autopilot, 1000));
            if (whole) {
                REQUIRE(world.load().state == State::Complete);
            } else {
                world.params.load(1);
                world.run(500ms);
            }
            cut(world, 6s, [&]() {
                for (auto &entry : world.vehicle.table) {
                    entry.bits = std::bit_cast<uint32_t>(std::bit_cast<float>(entry.bits) + 5000.f);
                }
                world.vehicle.hash += 1;
                world.vehicle.uid2 = 8;
            });
            REQUIRE(world.status().whole == whole);
            REQUIRE(world.params.list(1).size() > 100);
            world.toApp = [](const auto &message) { return isVersion(message) ? 0 : 1; };
            world.params.load(1);
            bool together = false;
            for (int i = 0; i < 300 && !together; ++i) {
                world.step();
                const auto list = world.params.list(1);
                const auto second = std::count_if(list.begin(), list.end(), [](const auto &one) { return std::get<float>(one.second.value.value) >= 5000.f; });
                together = second > 0 && second < std::ptrdiff_t(list.size());
            }
            CHECK_FALSE(together);
        }
    }
}

TEST_CASE("the last hash of PX4 does not come: the list is complete, with a warning")
{
    for (const bool first : {true, false}) {                    // the one before the list
        CAPTURE(first);
        ParamWorld world(ParamVehicle(kPx4, 100));
        world.toApp = [first, n = 0](const auto &message) mutable {
            return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "_HASH_CHECK" && !(++n == 1 && first) ? 0 : 1;
        };
        const auto status = world.load();
        CHECK(status.state == State::Complete);
        CHECK(status.why.reason == dh::Params::Reason::NotProven);
        CHECK(status.why.find("hash") != std::string::npos);
        world.toApp = [](const auto &) { return 1; };
        CHECK(world.load().state == State::Complete);
        CHECK(world.status().why.empty());
    }
}

// PX4: a parameter that no module has used yet is not in its list, but it answers for it by the name and takes a value

namespace {
struct Unlisted : WriteWorld
{
    using Reason = dh::Params::Reason;

    explicit Unlisted(uint8_t autopilot = kPx4) : WriteWorld(autopilot)
    {
        vehicle.unused = {{"HIDDEN", MAV_PARAM_TYPE_INT32, 3}, {"HIDDEN_F", MAV_PARAM_TYPE_REAL32, std::bit_cast<uint32_t>(1.5f)}};
        vehicle.names.clear();
    }
    uint32_t hidden(size_t at = 0) const { return vehicle.unused[at].bits; }
    /// The list is the same as before and is still right: nothing was read again, and nothing was said
    void listStays()
    {
        run(8s);
        CHECK(status().state == State::Complete);
        CHECK(status().why.empty());
        CHECK(vehicle.lists == 1);
        CHECK(params.list(1).size() == 5);
        CHECK_FALSE(params.param(1, "HIDDEN"));
        CHECK(right());
    }
};
const auto isAbout = [](const mavlink_message_t &message, const std::string &name) { return isValue(message) && idOf(message) == name; };
} // namespace

TEST_CASE("PX4, not in the list: read by its name, written, confirmed, and the result says that it is not in the list")
{
    Unlisted world;
    std::vector<uint32_t> order;
    world.toVehicle = [&](const auto &message) {
        if (isSet(message) || isRead(message)) {
            order.push_back(message.msgid);
        }
        return 1;
    };
    const auto result = world.written({{"P0001", 9.f}, {"HIDDEN", int64_t(16777217)}, {"HIDDEN_F", 2.5f}}, 5s);
    for (const auto &one : result) {
        CHECK(one.how == How::Written);
        CHECK(one.why.empty());
    }
    CHECK_FALSE(result[0].unlisted);
    CHECK(result[1].unlisted);
    CHECK(result[2].unlisted);
    CHECK(world.hidden() == 16777217);
    CHECK(world.hidden(1) == std::bit_cast<uint32_t>(2.5f));
    CHECK(world.vehicle.names == std::vector<std::string>{"HIDDEN", "HIDDEN_F"});
    CHECK(world.vehicle.sets == std::vector<std::string>{"P0001", "HIDDEN", "HIDDEN_F"});
    REQUIRE(order.size() == 5);                     // everything is known before anything is written
    CHECK(order[1] == MAVLINK_MSG_ID_PARAM_REQUEST_READ);
    CHECK(order[2] == MAVLINK_MSG_ID_PARAM_SET);
    world.listStays();
}

TEST_CASE("PX4, not in the list and no answer to the reading: refused with the reason, and nothing at all is sent")
{
    Unlisted world;
    world.toApp = [](const auto &message) { return isAbout(message, "HIDDEN") ? 0 : 1; };
    const auto result = world.written({{"P0001", 9.f}, {"HIDDEN", int64_t(4)}});
    CHECK(result[0].how == How::NotSent);
    CHECK(result[0].why.empty());
    CHECK(result[1].how == How::NotSent);
    CHECK(result[1].why.reason == dh::Params::Reason::NoAnswer);
    CHECK(world.vehicle.names.size() == 5);
    CHECK(world.vehicle.sets.empty());
    world.listStays();
}

TEST_CASE("PX4, not in the list: what cannot be right is refused after the reading, and nothing is sent")
{
    using Reason = dh::Params::Reason;
    Unlisted world;
    const auto refused = [&](dh::Params::Change change, Reason why) {
        CAPTURE(change.name);
        const auto result = world.written({{"P0001", 9.f}, std::move(change), {"HIDDEN_F", 7.f}}, 2s);
        CHECK(result[1].how == How::NotSent);
        CHECK(result[1].why.reason == why);
        CHECK(result[0].why.empty());
        CHECK(result[2].why.empty());
        CHECK(world.vehicle.sets.empty());
    };
    refused({"HIDDEN", 1.5f}, Reason::CannotHold);
    refused({"HIDDEN", int64_t(1) << 31}, Reason::CannotHold);
    refused({"HIDDEN", int64_t(4), int64_t(2)}, Reason::OtherThanShown);
    refused({"NO_SUCH", 1.f}, Reason::NoSuchParameter);
    world.vehicle.names.clear();
    refused({"_HASH_CHECK", int64_t(1)}, Reason::NoSuchParameter);      // PX4 does something else then
    refused({"HIDDEN_AND_TOO_LONG", 1.f}, Reason::NoSuchParameter);     // cut off it would be another one
    CHECK(std::set<std::string>(world.vehicle.names.begin(), world.vehicle.names.end()) == std::set<std::string>{"HIDDEN_F"});
    CHECK(world.written({{"HIDDEN", int64_t(4), int64_t(3)}})[0].how == How::Written);
    CHECK(world.hidden() == 4);
}

TEST_CASE("PX4, not in the list and armed: refused with the reason, whatever `when` says, and not even read")
{
    Unlisted world;
    arms(world, true);
    world.run(1s);
    auto result = world.written({{"P0001", 9.f}, {"HIDDEN", int64_t(4)}}, 1s);
    CHECK(result[1].how == How::NotSent);
    CHECK(result[1].why.reason == dh::Params::Reason::Armed);
    CHECK(world.vehicle.names.empty());
    CHECK(world.vehicle.sets.empty());
    CHECK(world.written({{"P0001", 9.f}})[0].how == How::Written);      // the others as before

    arms(world, false);
    world.run(1s);
    world.beats = false;                            // nobody knows any more
    world.run(2200ms);                              // the last one came 0.9 s before
    result = world.written({{"HIDDEN", int64_t(4)}}, 1s);
    CHECK(result[0].why.reason == dh::Params::Reason::MayBeArmed);
    CHECK(world.hidden() == 3);
}

TEST_CASE("PX4, not in the list, and armed meanwhile: not sent after that")
{
    for (const bool sent : {false, true}) {
        CAPTURE(sent);
        Unlisted world;
        world.toApp = [&](const auto &message) { return isAbout(message, "HIDDEN") && !sent ? 0 : 1; };     // else it is still being read
        int sets = 0;
        world.toVehicle = [&](const auto &message) { sets += isSet(message); return isSet(message) ? 0 : 1; };
        world.write({{"HIDDEN", int64_t(4)}});
        world.run(1s);
        CHECK(sets == int(sent));
        arms(world, true);
        world.toApp = [](const auto &) { return 1; };
        world.run(20s);
        REQUIRE(world.results.size() == 1);
        CHECK(sets == int(sent));
        CHECK(world.results[0][0].how == (sent ? How::OldValue : How::NotSent));
        CHECK_FALSE(world.results[0][0].why.empty());
        CHECK(world.hidden() == 3);
    }
}

TEST_CASE("PX4, not in the list: the vehicle refuses, makes another value of it, or its answers are lost")
{
    Unlisted world;
    world.vehicle.refuses["HIDDEN"] = MAV_PARAM_ERROR_READ_ONLY;
    CHECK(world.written({{"HIDDEN", int64_t(4)}})[0].how == How::Refused);
    world.vehicle.refuses.clear();
    world.vehicle.insists["HIDDEN"] = 8;
    CHECK(world.written({{"HIDDEN", int64_t(4)}})[0].how == How::OtherValue);
    world.vehicle.insists.clear();

    world.vehicle.sets.clear();
    world.toApp = [&](const auto &message) { return isAbout(message, "HIDDEN") && !world.vehicle.sets.empty() ? 0 : 1; };
    const auto result = world.written({{"HIDDEN", int64_t(4)}});
    CHECK(result[0].how == How::Unknown);
    CHECK_FALSE(result[0].why.empty());
    CHECK(world.vehicle.sets.size() == 5);
    world.toApp = [](const auto &) { return 1; };
    world.listStays();                              // it says nothing about this one, and so it is still right
}

TEST_CASE("PX4, not in the list, and the vehicle is lost while it is read: refused, and never sent by itself")
{
    Unlisted world;
    world.toApp = [](const auto &message) { return isAbout(message, "HIDDEN") ? 0 : 1; };
    world.write({{"HIDDEN", int64_t(4)}});
    world.run(500ms);
    cut(world, 6s);
    world.toApp = [](const auto &) { return 1; };
    world.run(20s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0][0].how == How::NotSent);
    CHECK_FALSE(world.results[0][0].why.empty());
    CHECK(world.vehicle.sets.empty());
}

TEST_CASE("PX4, many that are not in the list: some are asked for at once, never more than there is room for")
{
    Unlisted world;
    world.vehicle.unused.clear();
    std::vector<dh::Params::Change> changes;
    for (int i = 0; i < 40; ++i) {
        const std::string name = "H" + std::to_string(i);
        world.vehicle.unused.push_back({name, MAV_PARAM_TYPE_INT32, 1});
        changes.push_back({name, int64_t(i)});
    }
    world.mostAtOnce = 0;
    const auto result = world.written(changes, 20s);
    CHECK(std::all_of(result.begin(), result.end(), [](const auto &one) { return one.how == How::Written && one.unlisted; }));
    CHECK(world.mostAtOnce > 1);
    CHECK(world.mostAtOnce <= 10);
}

TEST_CASE("PX4 says something about one that is not in its list while the list is read: it does not get into it")
{
    Unlisted world;
    world.params.load(1);
    world.meanwhile = [&]() { world.wire->handler->received(Vehicle::bytes(world.vehicle.value(world.vehicle.unused[0], 65535, 5))); };
    const auto status = world.load();
    CHECK(status.state == State::Complete);
    CHECK(status.why.empty());
    CHECK_FALSE(world.params.param(1, "HIDDEN"));
    CHECK(world.right());
}

TEST_CASE("ArduPilot, not in the list: refused as before, without a question")
{
    Unlisted world(kArduPilot);
    const auto result = world.written({{"P0001", 9.f}, {"HIDDEN", int64_t(4)}}, 1s);
    CHECK(result[1].how == How::NotSent);
    CHECK(result[1].why.reason == dh::Params::Reason::NoSuchParameter);
    CHECK(world.vehicle.names.empty());
    CHECK(world.vehicle.sets.empty());
}

// PX4 answers a request for a single one at once and keeps no queue of them. How long an answer takes is a matter of the link, and
// a request that is lost must not keep its place for long

namespace {
/// PX4. Of its list `gone` never come. What it sends takes `delay`
struct SlowLink : ParamWorld
{
    using Time = dh::Params::Time;
    std::chrono::milliseconds delay{200};
    std::vector<std::pair<Time, mavlink_message_t>> under;
    std::map<int, std::vector<Time>> asked;             ///< for each index
    std::function<bool(int index, size_t nth)> loses = [](int, size_t) { return false; };       ///< the nth request for it, from 1
    size_t mostUnder = 0;                               ///< requests whose answer was still to come

    SlowLink(uint8_t autopilot, int count, std::function<bool(int)> gone) : ParamWorld(ParamVehicle(autopilot, count))
    {
        toApp = losesFirst(std::move(gone));
        toVehicle = [this](const mavlink_message_t &message) {
            if (!isRead(message) || mavlink_msg_param_request_read_get_param_index(&message) < 0) {
                return 1;
            }
            const int index = mavlink_msg_param_request_read_get_param_index(&message);
            asked[index].push_back(now);
            return loses(index, asked[index].size()) ? 0 : 1;
        };
        order = [this](std::vector<mavlink_message_t> &coming) {
            for (const mavlink_message_t &message : std::exchange(coming, {})) {
                under.emplace_back(now + delay, message);
            }
            mostUnder = std::max(mostUnder, size_t(std::count_if(under.begin(), under.end(), [this](const auto &one) {
                return isValue(one.second) && asked.contains(mavlink_msg_param_value_get_param_index(&one.second));
            })));
            std::erase_if(under, [&](const auto &one) {
                if (one.first > now) {
                    return false;
                }
                coming.push_back(one.second);
                return true;
            });
        };
    }
    size_t requests() const
    {
        size_t all = 0;
        for (const auto &[index, times] : asked) {
            all += times.size();
        }
        return all;
    }
    /// From the first request for a single one to the end of the list
    std::chrono::milliseconds timeOfGaps()
    {
        CHECK(load().state == State::Complete);
        REQUIRE_FALSE(asked.empty());
        Time first = now;
        for (const auto &[index, times] : asked) {
            first = std::min(first, times.front());
        }
        CHECK(right());
        return std::chrono::duration_cast<std::chrono::milliseconds>(now - first);
    }
};
} // namespace

TEST_CASE("PX4, a fifth of the list is missing and nearly half of the requests are lost: those are asked for again as soon as an answer should have come")
{
    SlowLink world(kPx4, 960, [](int index) { return index % 5 == 1; });
    world.loses = [](int index, size_t nth) { return nth == 1 && index % 9 < 4; };
    const auto took = world.timeOfGaps();
    CHECK_MESSAGE(took <= 10s, took.count(), " ms");
    CHECK(world.vehicle.lists == 1);
    CHECK(world.mostUnder <= 10);
    CHECK(world.mostAtOnce <= 10);
}

TEST_CASE("PX4, more than a quarter of every list is lost, and most single requests twice: the list comes again before the missing ones are asked for one by one")
{
    SlowLink world(kPx4, 960, [](int) { return false; });
    std::map<int, int> sent;                                    // measured with commands-bad-link: 28 % do not come
    world.toApp = [&](const auto &message) {
        if (!isValue(message) || world.asked.contains(mavlink_msg_param_value_get_param_index(&message))) {
            return 1;
        }
        const int index = mavlink_msg_param_value_get_param_index(&message);
        return (index * 37 + 61 * sent[index]++) % 100 < 28 ? 0 : 1;
    };
    world.loses = [](int index, size_t nth) { return nth <= 2 && index % 4 != 0; };
    const auto start = world.now;
    const auto status = world.load();
    CHECK_MESSAGE(status.state == State::Complete, status.why, ", missing ", status.missing.size());
    CHECK(world.right());
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(world.now - start);
    CHECK_MESSAGE(took <= 12s, took.count(), " ms");
    CHECK(world.vehicle.lists >= 2);
    CHECK(world.vehicle.lists <= 4);
    CHECK_MESSAGE(world.asked.size() <= 192, world.asked.size());
    CHECK(world.mostUnder <= 10);
}

TEST_CASE("PX4, much of the list is missing, and what has come is changed before it comes again: the old value is never called right")
{
    for (const bool said : {true, false}) {                     // or only the hash says it
        CAPTURE(said);
        SlowLink world(kPx4, 600, [](int index) { return index % 3 == 1; });
        world.vehicle.hashIsReal = true;
        bool changed = false;
        world.meanwhile = [&]() {
            if (!changed && world.vehicle.lists == 2) {
                changed = true;
                world.vehicle.table[0].bits = std::bit_cast<uint32_t>(77.f);
            }
        };
        const auto before = world.toApp;
        world.toApp = [&, before](const auto &message) {        // the second list does not bring it
            return !said && changed && world.vehicle.lists == 2 && isAbout(message, "P0000") ? 0 : before(message);
        };
        CHECK(world.load().state == State::Complete);
        REQUIRE(changed);
        CHECK(world.right());
    }
}

TEST_CASE("PX4, much of the list is missing, and it does not send it again: the missing ones are read one by one")
{
    SlowLink world(kPx4, 300, [](int index) { return index % 3 == 1; });
    const auto single = world.toVehicle;
    int lists = 0;
    world.toVehicle = [&, single](const auto &message) {
        return message.msgid == MAVLINK_MSG_ID_PARAM_REQUEST_LIST && ++lists > 1 ? 0 : single(message);
    };
    CHECK(world.load().state == State::Complete);
    CHECK(world.right());
    CHECK(world.asked.size() == 100);
    CHECK(lists <= 4);
}

TEST_CASE("ArduPilot, much of the list is missing: its long list is asked for once, as before")
{
    SlowLink world(kArduPilot, 300, [](int index) { return index % 3 == 1; });
    CHECK(world.load().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 1);
    CHECK(world.asked.size() == 100);
}

TEST_CASE("PX4 on a slow link: what takes long is not lost, and nothing is asked for twice")
{
    SlowLink world(kPx4, 300, [](int index) { return index % 5 == 1; });
    world.delay = 1200ms;
    (void) world.timeOfGaps();
    CHECK(world.asked.size() == 60);
    CHECK(world.requests() == 60);
}

TEST_CASE("PX4, the link gets slow while the missing ones are read: it is noticed, and not asked for everything again and again")
{
    SlowLink world(kPx4, 1000, [](int index) { return index % 5 == 1; });
    world.meanwhile = [&]() { world.delay = world.asked.size() > 60 ? 1200ms : 200ms; };
    (void) world.timeOfGaps();
    CHECK(world.asked.size() == 200);
    CHECK_MESSAGE(world.requests() <= 260, world.requests());
}

TEST_CASE("PX4 is asked five times for each missing one, and waits as long as before for the last answer")
{
    for (const bool ever : {true, false}) {
        CAPTURE(ever);
        SlowLink world(kPx4, 300, [](int index) { return index % 10 == 1; });
        world.loses = [ever](int index, size_t nth) { return index == 101 && (nth < 5 || !ever); };
        const auto status = world.load();
        CHECK(status.state == (ever ? State::Complete : State::Incomplete));
        const auto &times = world.asked.at(101);
        REQUIRE(times.size() == 5);
        CHECK(times[1] - times[0] < 1500ms);
        if (!ever) {
            CHECK(status.missing == std::vector<uint16_t>{101});
            CHECK(world.now - times[0] >= 7500ms);
        }
    }
}

TEST_CASE("ArduPilot has a queue: a missing one is asked for again after 1.5 s, and not earlier")
{
    SlowLink world(kArduPilot, 300, [](int index) { return index % 5 == 1; });
    world.loses = [](int index, size_t nth) { return nth == 1 && index % 2 == 1; };
    (void) world.timeOfGaps();
    for (const auto &[index, times] : world.asked) {
        for (size_t i = 1; i < times.size(); ++i) {
            CHECK(times[i] - times[i - 1] >= 1500ms);
        }
    }
    CHECK(world.mostAtOnce <= 10);
}

/// Over ExpressLRS the answer stands behind the telemetry. Asked again before it is there, the vehicle seems not to answer at all
TEST_CASE("slow link: what is missing is asked for once, when it is known how long an answer takes")
{
    for (const bool measured : {false, true}) {
        CAPTURE(measured);
        ParamWorld world(ParamVehicle(kArduPilot, 300));
        dh::RoundTrip roundTrip(world.engine, [&world]() { return world.now; });
        if (measured) {
            world.params.measureWith(roundTrip);
        }
        world.toApp = losesFirst([](int index) { return index >= 50 && index < 250; });
        std::deque<std::pair<dh::Engine::Time, mavlink_message_t>> late;
        world.toVehicle = [&](const mavlink_message_t &message) {
            if (message.msgid == MAVLINK_MSG_ID_TIMESYNC && mavlink_msg_timesync_get_tc1(&message) == 0) {
                mavlink_message_t answer{};
                (void) mavlink_msg_timesync_pack_status(1, MAV_COMP_ID_AUTOPILOT1, &world.vehicle.status, &answer, 1,
                                                        mavlink_msg_timesync_get_ts1(&message), message.sysid, message.compid);
                late.emplace_back(world.now + 2s, answer);
            }
            return 1;
        };
        world.order = [&](std::vector<mavlink_message_t> &coming) {
            for (const mavlink_message_t &message : std::exchange(coming, {})) {
                late.emplace_back(world.now + 2s, message);
            }
            for (; !late.empty() && late.front().first <= world.now; late.pop_front()) {
                coming.push_back(late.front().second);
            }
        };
        world.meanwhile = [&]() { roundTrip.tick(); };
        const auto status = world.load(200s);
        CHECK_MESSAGE((status.state == State::Complete) == measured, static_cast<const std::string &>(status.why), ", known ", status.known, ", reads ", status.reads);
        if (measured) {
            CHECK(world.right());
            CHECK(world.vehicle.reads.size() == 200);
        }
        // Nothing goes on any more, and nothing is asked of the vehicle
        world.run(3s);
        int questions = 0;
        world.toVehicle = [&](const auto &message) { questions += message.msgid == MAVLINK_MSG_ID_TIMESYNC; return 1; };
        world.run(10s);
        CHECK(questions == 0);
    }
}
