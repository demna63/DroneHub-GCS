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

TEST_CASE("the same vehicle comes back: its list is right again without being read, also when the first question for its number is lost")
{
    ParamWorld world(ParamVehicle(kPx4, 50));
    CHECK(world.load().state == State::Complete);
    auto same = world.vehicle;
    same.answers = true;
    replace(world, same);
    world.vehicle.versions = 0;
    world.toApp = [n = 0](const auto &message) mutable { return message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION && ++n == 1 ? 0 : 1; };
    world.run(10s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 1);                    // the first one
    CHECK(world.vehicle.versions == 2);
    world.vehicle.table[3].bits = std::bit_cast<uint32_t>(4.f);
    says(world, 3);
    CHECK(world.right());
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
