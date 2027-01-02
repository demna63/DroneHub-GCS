#include <doctest.h>

#include <cmath>
#include <cstring>

#include "Commands.h"
#include "FakeCommands.h"
#include "CheckReason.h"

using namespace fake;

namespace dh {
static doctest::String toString(Commands::How how)
{
    constexpr const char *kNames[] = {"Done", "Refused", "NotDone", "Unknown", "Replaced", "NotSent"};
    return kNames[size_t(how)];
}
} // namespace dh

namespace {

using Event = dh::Commands::Event;
using Reason = dh::Commands::Reason;

constexpr uint32_t px4(uint32_t main, uint32_t sub = 0) { return main << 16 | sub << 24; }

struct Told : dh::RefusalReasons
{
    int watches = 0, dropped = 0;
    std::vector<int> wanted;
    Found found;

    int watch(uint8_t) override { return ++watches; }
    void refused(int watch, Found then) override { wanted.push_back(watch); found = std::move(then); }
    void drop(int) override { ++dropped; }
};

struct VehicleWorld : CommandWorld
{
    dh::Commands commands{engine, trip, [this]() { return now; }};
    std::vector<dh::Commands::Result> told;
    std::vector<Event> happened;                ///< but the changes
    std::vector<Event> changes;
    dh::Commands::Done done = [this](const auto &result) { checkReason(result.why); told.push_back(result); };

    explicit VehicleWorld(uint8_t autopilot = MAV_AUTOPILOT_ARDUPILOTMEGA)
    {
        tick = [this]() { commands.tick(); };
        commands.onEvent([this](const Event &event) {
            const bool change = event.kind == Event::Kind::ArmedChanged || event.kind == Event::Kind::ModeChanged;
            (change ? changes : happened).push_back(event);
        });
        vehicle.autopilot = autopilot;
        if (autopilot == MAV_AUTOPILOT_PX4) {
            vehicle.mode = px4(4, 3);
        }
        run(2s);
    }
    void loseModes() { vehicle.loses = [](const auto &command) { return command.command == kMode; }; }
    void setMode(const char *name) { commands.setMode(1, name, done); take(); }
    void disarm() { commands.disarm(1, done); take(); }
};

} // namespace

TEST_SUITE_BEGIN("vehicle commands");

TEST_CASE("return, land and other modes: done when the vehicle shows it, with the numbers of each autopilot")
{
    struct Row { uint8_t autopilot; const char *name; float main, sub; uint32_t mode; };
    for (const Row &row : {Row{MAV_AUTOPILOT_ARDUPILOTMEGA, "rtl", 6, 0, 6}, Row{MAV_AUTOPILOT_ARDUPILOTMEGA, "land", 9, 0, 9},
                           Row{MAV_AUTOPILOT_ARDUPILOTMEGA, "loiter", 5, 0, 5}, Row{MAV_AUTOPILOT_PX4, "rtl", 4, 5, px4(4, 5)},
                           Row{MAV_AUTOPILOT_PX4, "land", 4, 6, px4(4, 6)}, Row{MAV_AUTOPILOT_PX4, "position", 3, 0, px4(3)}}) {
        CAPTURE(int(row.autopilot));
        CAPTURE(row.name);
        VehicleWorld world(row.autopilot);
        if (row.name == std::string_view("rtl")) {
            world.commands.rtl(1, world.done);
        } else if (row.name == std::string_view("land")) {
            world.commands.land(1, world.done);
        } else {
            world.commands.setMode(1, row.name, world.done);
        }
        world.run(1s);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::Done);
        CHECK(world.vehicle.mode == row.mode);
        REQUIRE(world.vehicle.sent.size() == 1);
        const mavlink_command_long_t &sent = world.vehicle.sent[0];
        CHECK(sent.command == kMode);
        CHECK(sent.param1 == float(MAV_MODE_FLAG_CUSTOM_MODE_ENABLED));
        CHECK(sent.param2 == row.main);
        CHECK(sent.param3 == row.sub);
        world.run(10s);
        CHECK(world.happened.empty());
    }
}

TEST_CASE("to return, to land and to hold are sent 5 times when they never arrive, another mode 3 times")
{
    struct Row { uint8_t autopilot; const char *name; int times; };
    for (const Row &row : {Row{MAV_AUTOPILOT_ARDUPILOTMEGA, "rtl", 5}, Row{MAV_AUTOPILOT_ARDUPILOTMEGA, "land", 5},
                           Row{MAV_AUTOPILOT_ARDUPILOTMEGA, "brake", 5}, Row{MAV_AUTOPILOT_ARDUPILOTMEGA, "loiter", 5},
                           Row{MAV_AUTOPILOT_ARDUPILOTMEGA, "auto", 3}, Row{MAV_AUTOPILOT_PX4, "rtl", 5},
                           Row{MAV_AUTOPILOT_PX4, "land", 5}, Row{MAV_AUTOPILOT_PX4, "mission", 3}}) {
        CAPTURE(int(row.autopilot));
        CAPTURE(row.name);
        VehicleWorld world(row.autopilot);
        world.loseModes();
        world.setMode(row.name);
        world.run(60s);
        CHECK(world.count(kMode) == row.times);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::NotDone);
        CHECK(world.told[0].sent == row.times);
    }
    VehicleWorld world(MAV_AUTOPILOT_PX4);
    world.vehicle.mode = px4(3);
    world.run(2s);
    world.loseModes();
    world.setMode("hold");
    world.run(60s);
    CHECK(world.count(kMode) == 5);
}

TEST_CASE("a newer command ends the repetition of the older one at once")
{
    VehicleWorld world;
    world.loseModes();
    world.commands.rtl(1, world.done);
    world.run(4s);
    const int before = world.count(kMode);
    REQUIRE(before >= 2);
    REQUIRE(before < 5);
    REQUIRE(world.told.empty());
    SUBCASE("hold") {
        world.vehicle.loses = {};
        world.setMode("brake");
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::Replaced);
        world.run(60s);
        REQUIRE(world.told.size() == 2);
        CHECK(world.told[1].how == How::Done);
        CHECK(world.count(kMode) == before + 1);
        CHECK(world.vehicle.sent.back().param2 == 17);
        CHECK(world.vehicle.mode == 17);
    }
}

TEST_CASE("one that has not gone out yet and is stopped is never sent")
{
    CommandWorld world;
    SUBCASE("the link has not taken it") {
        world.wire->takes = false;
        world.order(mode(6));
        world.sender->stop(1, kMode, {Reason::Newer, "something newer"});
        world.run(50ms);
        world.wire->takes = true;
    }
    SUBCASE("it waits for its turn") {
        world.vehicle.losesAcks = true;
        for (uint16_t number = 0; number < 4; ++number) {
            world.sender->send({.systemId = 1, .command = uint16_t(MAV_CMD_DO_SET_SERVO + number)}, [](const auto &) {});
        }
        world.order(mode(6));
        world.sender->stop(1, kMode, {Reason::Newer, "something newer"});
    }
    world.run(20s);
    REQUIRE(world.results.size() == 1);
    CHECK(world.results[0].how == How::NotSent);
    CHECK(world.results[0].why == "something newer");
    CHECK(world.count(kMode) == 0);
}

TEST_CASE("a mode does not end the repetition of a disarm")
{
    VehicleWorld world;
    world.vehicle.armed = true;
    world.run(1s);
    int lost = 0;
    world.vehicle.loses = [&lost](const auto &command) { return command.command == kArm && lost++ < 2; };
    world.disarm();
    world.run(100ms);
    world.setMode("stabilize");
    world.run(20s);
    CHECK(!world.vehicle.armed);
    CHECK(world.vehicle.mode == 0);
    CHECK(world.count(kArm) == 3);
}

TEST_CASE("the pilot chooses a mode with the transmitter: the older command is not sent any more")
{
    for (const uint8_t autopilot : {MAV_AUTOPILOT_ARDUPILOTMEGA, MAV_AUTOPILOT_PX4}) {
        CAPTURE(int(autopilot));
        const uint32_t chosen = autopilot == MAV_AUTOPILOT_PX4 ? px4(3) : 5;
        VehicleWorld world(autopilot);
        world.loseModes();
        for (const char *name : {"rtl", "land"}) {
            CAPTURE(name);
            world.vehicle.sent.clear();
            world.told.clear();
            world.vehicle.mode = autopilot == MAV_AUTOPILOT_PX4 ? px4(4, 3) : 4;
            world.run(2s);
            world.setMode(name);
            world.run(300ms);
            REQUIRE(world.count(kMode) == 1);
            world.vehicle.mode = chosen;
            world.beat(world.vehicle);
            world.vehicle.loses = {};               // a copy would arrive now, and change the mode of the pilot
            world.run(60s);
            CHECK(world.count(kMode) == 1);
            CHECK(world.vehicle.mode == chosen);
            REQUIRE(world.told.size() == 1);
            CHECK(world.told[0].how == How::Replaced);
            CHECK(world.told[0].why != "");
            world.loseModes();
        }
    }
}

TEST_CASE("the pilot has chosen just before, and the command has arrived: done, not replaced")
{
    VehicleWorld world;
    world.vehicle.there = world.vehicle.back = 200ms;
    world.vehicle.mode = 5;
    world.after(100ms, [&world]() { world.beat(world.vehicle); });     // still on its way when the user orders
    world.setMode("rtl");
    world.run(5s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Done);
    CHECK(world.vehicle.mode == 6);
}

TEST_CASE("an older mode of ours that comes late is not the pilot: the newer one is still sent again")
{
    VehicleWorld world;
    world.vehicle.there = 700ms;
    world.commands.rtl(1, world.done);
    world.run(100ms);
    int lost = 0;
    world.vehicle.loses = [&lost](const auto &command) { return command.command == kMode && command.param2 == 17 && lost++ < 1; };
    world.setMode("brake");
    world.run(20s);
    REQUIRE(world.told.size() == 2);
    CHECK(world.told[0].how == How::Replaced);
    CHECK(world.told[1].how == How::Done);
    CHECK(world.told[1].sent == 2);
    CHECK(world.vehicle.mode == 17);
}

TEST_CASE("the mode has changed while nothing was heard: a command to return is not sent again after that")
{
    VehicleWorld world;
    world.vehicle.beats = false;
    world.run(10s);
    world.loseModes();
    world.commands.rtl(1, world.done);
    world.take();
    CHECK(world.count(kMode) == 1);                 // tried also without a heartbeat
    world.run(500ms);
    world.vehicle.mode = 5;
    world.vehicle.beats = true;
    world.run(60s);
    CHECK(world.count(kMode) == 1);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Replaced);
}

TEST_CASE("nothing heard lately: to return, to land and to disarm are tried, another mode is not")
{
    VehicleWorld world;
    world.vehicle.beats = false;
    world.run(3200ms);
    SUBCASE("rtl") { world.setMode("rtl"); }
    SUBCASE("land") { world.setMode("land"); }
    SUBCASE("disarm") { world.disarm(); }
    SUBCASE("loiter") {
        world.setMode("loiter");
        CHECK(world.vehicle.sent.empty());
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::NotSent);
        return;
    }
    CHECK(world.vehicle.sent.size() == 1);
}

TEST_CASE("a mode that nobody can set is not sent")
{
    VehicleWorld world(MAV_AUTOPILOT_PX4);
    uint8_t system = 1;
    const char *name = "rtl";
    SUBCASE("not one of this autopilot") { name = "brake"; }
    SUBCASE("takeoff of PX4: the next arming would take off") { name = "takeoff"; }
    SUBCASE("a vehicle that is not known") { system = 9; }
    SUBCASE("a plane") {
        world.vehicle.type = MAV_TYPE_FIXED_WING;
        world.run(2s);
        CHECK(world.commands.modes(1).empty());
    }
    world.commands.setMode(system, name, world.done);
    world.run(10s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::NotSent);
    CHECK(world.told[0].why != "");
    CHECK(world.vehicle.sent.empty());
}

TEST_CASE("the modes that can be set")
{
    VehicleWorld world(MAV_AUTOPILOT_PX4);
    const auto modes = world.commands.modes(1);
    const auto has = [&modes](std::string_view name) { return std::ranges::count(modes, name, &dh::Mode::name) == 1; };
    CHECK(has("rtl"));
    CHECK(has("hold"));
    CHECK(!has("takeoff"));
    CHECK(world.commands.modes(9).empty());
}

TEST_CASE("disarm: five times, never by force, and stops as soon as it is so")
{
    VehicleWorld world;
    world.vehicle.armed = true;
    world.run(1s);
    int lost = 0, toLose = 3;
    world.vehicle.loses = [&](const auto &command) { return command.command == kArm && lost++ < toLose; };
    SUBCASE("three are lost") {}
    SUBCASE("all are lost") { toLose = 100; }
    world.disarm();
    world.run(60s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == (toLose == 3 ? How::Done : How::NotDone));
    CHECK(world.count(kArm) == (toLose == 3 ? 4 : 5));
    for (const auto &sent : world.vehicle.sent) {
        CHECK(sent.param1 == 0);
        CHECK(sent.param2 == 0);
    }
}

TEST_CASE("disarm goes out at once also while another one of its number is open")
{
    VehicleWorld world;
    world.vehicle.armed = true;
    world.run(1s);
    world.vehicle.loses = [](const auto &command) { return command.command == kArm; };
    world.disarm();
    world.disarm();
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Replaced);
    CHECK(world.count(kArm) == 2);
}

TEST_CASE("the reasons of a refusal come from who listens to the texts")
{
    VehicleWorld world;
    Told reasons;
    world.commands.explainBy(&reasons);
    world.vehicle.armed = true;
    world.run(1s);
    SUBCASE("refused: told when the reasons are there") {
        world.vehicle.answers = {MAV_RESULT_FAILED};
        world.setMode("auto");
        world.run(5s);
        CHECK(world.told.empty());
        REQUIRE(reasons.wanted == std::vector<int>{1});
        reasons.found({"Mode change to Auto failed: init failed"});
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::Refused);
        CHECK(world.told[0].result == uint8_t(MAV_RESULT_FAILED));
        CHECK(world.told[0].reasons == std::vector<std::string>{"Mode change to Auto failed: init failed"});
        CHECK(reasons.dropped == 0);
    }
    SUBCASE("done: nobody asks") {
        world.setMode("auto");
        world.run(5s);
        REQUIRE(world.told.size() == 1);
        CHECK(reasons.watches == 1);
        CHECK(reasons.dropped == 1);
        CHECK(reasons.wanted.empty());
    }
    SUBCASE("not sent") {
        world.setMode("no such mode");
        CHECK(world.told.size() == 1);
        CHECK(reasons.watches == reasons.dropped);
    }
}

TEST_CASE("to disarm in the air is refused: ArduCopter does not say why, so we do")
{
    VehicleWorld world;
    Told reasons;
    world.commands.explainBy(&reasons);
    world.vehicle.armed = true;
    world.run(1s);
    const auto landed = [&world](uint8_t state) {
        world.vehicle.state = state == MAV_LANDED_STATE_IN_AIR ? MAV_STATE_ACTIVE : MAV_STATE_STANDBY;
        world.beat(world.vehicle);
        world.speak([&](mavlink_message_t &message) {
            (void) mavlink_msg_extended_sys_state_pack_status(1, 1, &world.vehicle.status, &message, MAV_VTOL_STATE_UNDEFINED, state);
        });
    };
    world.vehicle.answers = {MAV_RESULT_FAILED};
    bool ours = false;
    std::vector<std::string> words;
    SUBCASE("in the air, no text") { landed(MAV_LANDED_STATE_IN_AIR); ours = true; }
    SUBCASE("in the air, with a text") { landed(MAV_LANDED_STATE_IN_AIR); words = {"Disarming denied: not landed"}; }
    SUBCASE("on the ground") { landed(MAV_LANDED_STATE_ON_GROUND); }
    SUBCASE("not known") {}
    world.disarm();
    world.run(1s);
    REQUIRE(reasons.found);
    reasons.found(words);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Refused);
    CHECK((world.told[0].why.find("in the air") != std::string::npos) == ours);
    CHECK(world.count(kArm) == 1);
}

namespace {
constexpr uint16_t kChecks = MAV_CMD_RUN_PREARM_CHECKS;

struct TextsWorld : VehicleWorld
{
    explicit TextsWorld(uint8_t autopilot = MAV_AUTOPILOT_PX4) : VehicleWorld(autopilot)
    {
        commands.explain();
        vehicle.armed = true;
        run(1s);
        vehicle.answers = {MAV_RESULT_FAILED};
    }
    void says(const std::string &words)
    {
        speak([&](mavlink_message_t &message) {
            mavlink_statustext_t values{};
            values.severity = MAV_SEVERITY_CRITICAL;
            std::copy(words.begin(), words.end(), values.text);
            (void) mavlink_msg_statustext_encode_status(1, 1, &vehicle.status, &message, &values);
        });
    }
};
} // namespace

TEST_CASE("the vehicle refuses and says why: the user reads it")
{
    bool px4 = false;
    SUBCASE("ArduCopter") {}
    SUBCASE("PX4") { px4 = true; }
    TextsWorld world(px4 ? MAV_AUTOPILOT_PX4 : MAV_AUTOPILOT_ARDUPILOTMEGA);
    world.disarm();
    world.says("Disarming denied: not landed");
    world.run(5s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Refused);
    CHECK(world.told[0].reasons == std::vector<std::string>{"Disarming denied: not landed"});
    CHECK(world.count(kChecks) == (px4 ? 1 : 0));               // there the text is only general
}

TEST_CASE("the vehicle refuses two commands and does not say why: its checks are asked for once, and both are told")
{
    TextsWorld world;
    world.vehicle.answers = {MAV_RESULT_FAILED, MAV_RESULT_FAILED, MAV_RESULT_IN_PROGRESS};
    world.setMode("mission");
    world.disarm();
    world.run(500ms);
    CHECK(world.told.empty());
    REQUIRE(world.count(kChecks) == 1);
    world.run(3s);
    CHECK(world.told.empty());                  // they take their time, for both
    world.says("Preflight: GPS fix too low");
    world.ack(kChecks, MAV_RESULT_ACCEPTED);
    world.run(5s);
    CHECK(world.count(kChecks) == 1);
    REQUIRE(world.told.size() == 2);
    for (const auto &result : world.told) {
        CHECK(result.how == How::Refused);
        CHECK(result.reasons == std::vector<std::string>{"Preflight: GPS fix too low"});
    }
    world.vehicle.answers = {MAV_RESULT_FAILED};
    world.disarm();                             // and the next time they are asked for again
    world.run(5s);
    CHECK(world.count(kChecks) == 2);
    CHECK(world.told.size() == 3);
}

TEST_CASE("the checks are asked for up to three times when nobody answers, and not at all in the air")
{
    TextsWorld world;
    world.vehicle.loses = [](const auto &command) { return command.command == kChecks; };
    bool flies = false;
    SUBCASE("on the ground") {}
    SUBCASE("in the air")
    {
        flies = true;
        world.speak([&](mavlink_message_t &message) {
            (void) mavlink_msg_extended_sys_state_pack_status(1, 1, &world.vehicle.status, &message, MAV_VTOL_STATE_UNDEFINED, MAV_LANDED_STATE_IN_AIR);
        });
    }
    world.disarm();
    world.run(30s);
    CHECK(world.count(kChecks) == (flies ? 0 : 3));
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Refused);
    CHECK(world.told[0].reasons.empty());
    CHECK(world.told[0].why.empty() == !flies);
}

TEST_CASE("who is told why it was refused may end the commands")
{
    CommandWorld world;
    auto commands = std::make_unique<dh::Commands>(world.engine, world.trip, [&world]() { return world.now; });
    commands->explain();
    world.tick = [&]() {
        if (commands) {
            commands->tick();
        }
    };
    world.vehicle.armed = true;
    world.vehicle.answers = {MAV_RESULT_FAILED, MAV_RESULT_FAILED};
    world.run(1s);
    int told = 0;
    commands->disarm(1, [&](const auto &) { ++told; commands.reset(); });
    commands->rtl(1, [&](const auto &) { ++told; commands.reset(); });
    world.run(10s);
    CHECK(!commands);
    CHECK(told == 1);
}

TEST_CASE("the way to the vehicle seems deaf: to arm, to disarm and to return are sent all the same, for they may arrive")
{
    VehicleWorld world;
    // Two ways, and nobody says the number of the vehicle: whether it is the same one on the other way is not known
    const auto second = world.link().first;
    Vehicle other = world.vehicle;
    auto next = world.now;
    world.tick = [&world, &other, &next, second]() {
        world.commands.tick();
        if (world.now >= next) {
            next = world.now + 1000ms;
            second->handler->received(other.heartbeat());
        }
        for (const mavlink_message_t &message : second->takeSent()) {
            mavlink_timesync_t values;
            if (message.msgid == MAVLINK_MSG_ID_TIMESYNC && mavlink_msg_timesync_get_tc1(&message) == 0) {
                mavlink_msg_timesync_decode(&message, &values);
                values.tc1 = int64_t(1) << 61;                  // no time that could be compared
                values.target_system = message.sysid;
                values.target_component = message.compid;
                mavlink_message_t answer{};
                (void) mavlink_msg_timesync_encode_status(1, 1, &other.status, &answer, &values);
                second->handler->received(Vehicle::bytes(answer));
            }
        }
    };
    world.vehicle.armed = other.armed = true;
    world.vehicle.saysTime = false;
    world.run(60s);
    REQUIRE(world.engine.vehicle(1)->deaf);
    SUBCASE("disarm") { world.disarm(); }
    SUBCASE("return") { world.setMode("rtl"); }
    SUBCASE("arm") {
        world.vehicle.armed = other.armed = false;
        world.run(2s);
        REQUIRE(world.engine.vehicle(1)->deaf);
        world.commands.checkBy([](uint8_t, auto say) { say(true, ""); });
        world.commands.arm(1, world.done);
        world.take();
    }
    world.run(2s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Done);
    CHECK(world.told[0].sent == 1);
}

TEST_CASE("disarmed, and armed again by a late copy: it is said once, and nothing is sent")
{
    VehicleWorld world;
    world.vehicle.armed = true;
    world.run(1s);
    world.disarm();
    world.run(1s);
    REQUIRE(world.told.size() == 1);
    REQUIRE(world.told[0].how == How::Done);
    SUBCASE("soon") {
        world.vehicle.armed = true;
        world.run(10s);
        REQUIRE(world.happened.size() == 1);
        CHECK(world.happened[0].kind == Event::Kind::ArmedAgain);
        CHECK(world.happened[0].systemId == 1);
    }
    SUBCASE("much later: somebody has armed it") {
        world.run(20s);
        world.vehicle.armed = true;
        world.run(5s);
        CHECK(world.happened.empty());
    }
    CHECK(world.vehicle.sent.size() == 1);
}

TEST_CASE("disarmed, and armed again by the user: that is no news")
{
    VehicleWorld world;
    world.commands.checkBy([](uint8_t, auto say) { say(true, ""); });
    world.vehicle.armed = true;
    world.run(1s);
    world.disarm();
    world.run(1s);
    REQUIRE(world.told.size() == 1);
    REQUIRE(world.told[0].how == How::Done);
    SUBCASE("it arms") {
        world.commands.arm(1, world.done);
        world.run(10s);
        REQUIRE(world.told.size() == 2);
        REQUIRE(world.told[1].how == How::Done);
        CHECK(world.happened.empty());
    }
    SUBCASE("the check says no, and a late copy arms it: that is said") {
        world.commands.checkBy([](uint8_t, auto say) { say(false, "no"); });
        world.commands.arm(1, world.done);
        world.take();
        REQUIRE(world.told.size() == 2);
        REQUIRE(world.told[1].how == How::NotSent);
        world.vehicle.armed = true;
        world.run(5s);
        REQUIRE(world.happened.size() == 1);
        CHECK(world.happened[0].kind == Event::Kind::ArmedAgain);
    }
}

TEST_CASE("the first order to arm comes after the user has disarmed, and his next one was not sent: it is said")
{
    VehicleWorld world;
    world.commands.checkBy([](uint8_t, auto say) { say(true, ""); });
    world.vehicle.loses = [](const auto &command) { return command.command == MAV_CMD_COMPONENT_ARM_DISARM && command.param1 == 1; };
    world.commands.arm(1, world.done);
    world.run(500ms);
    world.disarm();
    world.run(500ms);
    world.commands.arm(1, world.done);
    world.run(200ms);
    REQUIRE(!world.told.empty());
    REQUIRE(world.told.back().how == How::NotSent);
    REQUIRE(world.happened.empty());
    world.vehicle.armed = true;
    world.run(2s);
    REQUIRE(world.happened.size() == 1);
    CHECK(world.happened[0].kind == Event::Kind::ArmedAgain);
}

TEST_CASE("disarmed, and the next order of the user has not armed it: when it is armed all the same, it is said")
{
    VehicleWorld world;
    world.commands.checkBy([](uint8_t, auto say) { say(true, ""); });
    world.vehicle.armed = true;
    world.run(1s);
    world.disarm();
    world.run(200ms);
    REQUIRE(world.told.size() == 1);
    REQUIRE(world.told[0].how == How::Done);
    SUBCASE("refused") { world.vehicle.answers = {MAV_RESULT_FAILED}; }
    SUBCASE("it never arrives") { world.vehicle.loses = [](const auto &command) { return command.command == MAV_CMD_COMPONENT_ARM_DISARM && command.param1 == 1; }; }
    world.commands.arm(1, world.done);
    for (int i = 0; i < 400 && world.told.size() < 2; ++i) {
        world.run(20ms);
    }
    REQUIRE(world.told.size() == 2);
    REQUIRE(world.told[1].how != How::Done);
    REQUIRE(world.happened.empty());
    world.vehicle.armed = true;
    world.run(1100ms);                                  // a HEARTBEAT comes once a second
    REQUIRE(world.happened.size() == 1);
    CHECK(world.happened[0].kind == Event::Kind::ArmedAgain);
}

TEST_CASE("disarmed, and the vehicle refuses the next order: while its reasons are collected something arms it, and that is said")
{
    // As in the app, which explains what is refused: the user hears of the refusal only after the reasons
    for (const auto later : {100ms, 500ms, 1000ms, 1500ms}) {
        for (const bool says : {true, false}) {
            CAPTURE(later.count());
            CAPTURE(says);
            TextsWorld world(MAV_AUTOPILOT_ARDUPILOTMEGA);
            world.commands.checkBy([](uint8_t, auto say) { say(true, ""); });
            world.vehicle.answers = {MAV_RESULT_ACCEPTED, MAV_RESULT_FAILED};
            world.disarm();
            while (world.told.empty()) {
                world.run(10ms);
            }
            REQUIRE(world.told[0].how == How::Done);
            world.run(later);
            world.commands.arm(1, world.done);
            world.take();
            if (says) {
                world.says("Arm: Compass not calibrated");
            }
            world.run(100ms);
            REQUIRE(!world.vehicle.armed);
            world.vehicle.armed = true;             // a late copy
            world.run(10s);
            REQUIRE(world.told.size() == 2);
            CHECK(world.told[1].how == How::Refused);
            REQUIRE(world.happened.size() == 1);
            CHECK(world.happened[0].kind == Event::Kind::ArmedAgain);
        }
    }
}

TEST_CASE("disarmed, and an old order arms it while the next one is on its way, which is refused: said once unless it counts as done")
{
    for (const auto trip : {5ms, 100ms, 300ms, 600ms}) {
        for (const auto copy : {0ms, 50ms, 200ms, 500ms, 900ms, 1400ms}) {
            for (const uint8_t answer : {uint8_t(MAV_RESULT_FAILED), uint8_t(MAV_RESULT_TEMPORARILY_REJECTED)}) {
                CAPTURE(trip.count());
                CAPTURE(copy.count());
                CAPTURE(int(answer));
                VehicleWorld world;
                world.commands.checkBy([](uint8_t, auto say) { say(true, ""); });
                world.vehicle.armed = true;
                world.run(1s);
                world.vehicle.there = world.vehicle.back = trip;
                world.disarm();
                for (int i = 0; i < 1000 && world.told.empty(); ++i) {
                    world.run(10ms);
                }
                REQUIRE(world.told.size() == 1);
                world.vehicle.answers = {answer};
                world.commands.arm(1, world.done);
                world.take();
                world.run(copy);
                world.vehicle.armed = true;
                world.run(10s);
                REQUIRE(world.told.size() == 2);
                CHECK(world.happened.size() == (world.told[1].how == How::Done ? 0 : 1));
            }
        }
    }
}

TEST_CASE("the mode was changed, and an earlier one is back: it is said, and nothing is sent")
{
    VehicleWorld world;
    world.setMode("rtl");
    world.run(1s);
    world.setMode("brake");
    world.run(1s);
    REQUIRE(world.told.size() == 2);
    REQUIRE(world.told[1].how == How::Done);
    SUBCASE("the one that we ordered before") {
        world.vehicle.mode = 6;
        world.run(10s);
        REQUIRE(world.happened.size() == 1);
        CHECK(world.happened[0].kind == Event::Kind::ModeReverted);
        CHECK(world.happened[0].from == 17);
        CHECK(world.happened[0].to == 6);
    }
    SUBCASE("another one: the pilot") {
        world.vehicle.mode = 5;
        world.run(10s);
        CHECK(world.happened.empty());
    }
    CHECK(world.count(kMode) == 2);
}

TEST_CASE("PX4 has landed and goes to Hold by itself: nothing was reverted")
{
    VehicleWorld world(MAV_AUTOPILOT_PX4);
    world.vehicle.armed = true;
    world.run(1s);
    world.commands.land(1, world.done);
    world.run(1s);
    REQUIRE(world.told.size() == 1);
    REQUIRE(world.told[0].how == How::Done);
    world.vehicle.mode = px4(4, 3);
    SUBCASE("disarmed") {
        world.vehicle.armed = false;
        world.run(10s);
        CHECK(world.happened.empty());
    }
    SUBCASE("still armed: it does not land any more") {
        world.run(10s);
        CHECK(world.happened.size() == 1);
    }
}

TEST_CASE("who is told something may end it")
{
    CommandWorld world;
    auto commands = std::make_unique<dh::Commands>(world.engine, world.trip, [&world]() { return world.now; });
    world.tick = [&]() {
        if (commands) {
            commands->tick();
        }
    };
    int told = 0;
    SUBCASE("the result") {
        world.vehicle.armed = true;
        world.run(1s);
        commands->disarm(1, [&](const auto &) { ++told; commands.reset(); });
        commands->rtl(1, [&](const auto &) { ++told; commands.reset(); });
    }
    SUBCASE("at once: not sent") { commands->setMode(1, "no such mode", [&](const auto &) { ++told; commands.reset(); }); }
    SUBCASE("an event, and there is another one") {
        world.vehicle.armed = true;
        world.run(1s);
        commands->onEvent([&](const Event &) { ++told; commands.reset(); });
        commands->disarm(1, [](const auto &) {});
        commands->setMode(1, "loiter", [](const auto &) {});
        world.run(1200ms);
        world.vehicle.armed = true;
        world.vehicle.mode = 4;
    }
    world.run(5s);
    CHECK(!commands);
    CHECK(told == 1);
}

TEST_CASE("who is told the result can order the next thing")
{
    VehicleWorld world;
    world.vehicle.armed = true;
    world.run(1s);
    world.commands.land(1, [&world](const auto &) { world.commands.disarm(1, world.done); });
    world.run(2s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Done);
    CHECK(!world.vehicle.armed);
    CHECK(world.vehicle.mode == 9);
}

namespace {
constexpr uint16_t kTakeoff = MAV_CMD_NAV_TAKEOFF;
bool isArming(const mavlink_command_long_t &command) { return command.command == kArm; }

/// Ready to be armed, unless the check says no
struct ArmWorld : VehicleWorld
{
    bool ok = true;
    int checked = 0;
    std::function<void()> answer;               ///< of the check, when it takes its time
    bool slow = false;

    explicit ArmWorld(uint8_t autopilot = MAV_AUTOPILOT_ARDUPILOTMEGA) : VehicleWorld(autopilot)
    {
        commands.checkBy([this](uint8_t systemId, auto say) {
            CHECK(systemId == 1);
            ++checked;
            answer = [this, say]() { say(ok, ok ? "" : "the mission was changed by somebody else"); };
            if (!slow) {
                answer();
            }
        });
        height();
    }
    bool isPx4() const { return vehicle.autopilot == MAV_AUTOPILOT_PX4; }
    /// The vehicle stands 488.1 m above the sea
    void height()
    {
        speak([this](mavlink_message_t &message) {
            mavlink_global_position_int_t values{};
            values.alt = 488100;
            (void) mavlink_msg_global_position_int_encode_status(1, 1, &vehicle.status, &message, &values);
        });
    }
    void arm() { commands.arm(1, done); take(); }
    void takeoff(float metres = 10) { commands.takeoff(1, metres, done); take(); }
    int arms() const { return int(std::ranges::count_if(vehicle.sent, [](const auto &one) { return one.command == kArm && one.param1 == 1; })); }
    void pilot(uint32_t mode) { vehicle.mode = mode; beat(vehicle); }
};
/// Another mode that the pilot may choose
uint32_t pilots(const ArmWorld &world) { return world.isPx4() ? px4(3) : 5; }
} // namespace

TEST_CASE("arm and takeoff: what was ordered before a standstill goes no further after it")
{
    for (const uint8_t autopilot : {MAV_AUTOPILOT_ARDUPILOTMEGA, MAV_AUTOPILOT_PX4}) {
        for (const bool takesOff : {false, true}) {
            for (const bool answerFirst : {false, true}) {
                CAPTURE(int(autopilot));
                CAPTURE(takesOff);
                CAPTURE(answerFirst);
                ArmWorld world(autopilot);
                world.slow = true;
                takesOff ? world.takeoff() : world.arm();
                world.run(500ms);
                REQUIRE(world.checked == 1);
                world.vehicle.sent.clear();
                world.now += 30s;
                world.beat(world.vehicle);              // it has waited to be read
                if (answerFirst) {                      // than tick()
                    world.answer();
                    world.take();
                }
                world.run(100ms);
                world.answer();
                world.run(20s);
                CHECK(world.arms() == 0);
                CHECK(world.count(MAV_CMD_NAV_TAKEOFF) == 0);
                CHECK(world.count(MAV_CMD_DO_SET_MODE) == 0);
                REQUIRE(world.told.size() == 1);
                CHECK(world.told[0].how == How::NotSent);
                CHECK(world.told[0].why.reason == dh::Commands::Reason::StoodStill);
                // The next one is an order as always, also when it is given before tick() comes
                world.now += 30s;
                world.beat(world.vehicle);
                world.height();
                world.slow = false;
                world.arm();
                world.run(3s);
                CHECK(world.arms() == 1);
                REQUIRE(world.told.size() == 2);
                CHECK(world.told[1].how == How::Done);
            }
        }
    }
}

TEST_CASE("takeoff: the vehicle is armed during a standstill, and is not sent up after it")
{
    ArmWorld world;
    world.vehicle.back = 300ms;
    world.takeoff();
    while (world.arms() == 0) {
        world.run(10ms);
    }
    world.now += 30s;
    world.beat(world.vehicle);
    world.run(20s);
    CHECK(world.count(MAV_CMD_NAV_TAKEOFF) == 0);
    CHECK(world.arms() == 1);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Unknown);
    CHECK(world.told[0].why.reason == dh::Commands::Reason::StoodStill);
}

TEST_CASE("arm: sent once, only when the check allows it, and done when the vehicle shows it")
{
    ArmWorld world;
    SUBCASE("allowed") {
        world.arm();
        world.run(2s);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::Done);
        CHECK(world.told[0].sent == 1);
        REQUIRE(world.vehicle.sent.size() == 1);
        CHECK(world.vehicle.sent[0].param1 == 1);
        CHECK(world.vehicle.sent[0].param2 == 0);           // never by force
        CHECK(world.vehicle.sent[0].target_component == 1);
    }
    SUBCASE("not allowed") {
        world.ok = false;
        world.arm();
        world.run(10s);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::NotSent);
        CHECK(world.told[0].why.find("changed by somebody else") != std::string::npos);
        CHECK(world.vehicle.sent.empty());
    }
    SUBCASE("nobody checks") {
        world.commands.checkBy({});
        world.arm();
        world.run(10s);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::NotSent);
        CHECK(world.vehicle.sent.empty());
    }
    SUBCASE("not before the check has ended, and not twice") {
        world.slow = true;
        world.arm();
        world.arm();
        world.run(3s);
        CHECK(world.vehicle.sent.empty());
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::NotSent);
        world.answer();
        world.run(2s);
        CHECK(world.arms() == 1);
        REQUIRE(world.told.size() == 2);
        CHECK(world.told[1].how == How::Done);
        world.answer();                                     // once more is nothing
        world.run(2s);
        CHECK(world.arms() == 1);
        CHECK(world.told.size() == 2);
    }
}

TEST_CASE("arm: the answer is lost, and the heartbeat shows it: done. The order is lost: unknown, and not sent again")
{
    ArmWorld world;
    SUBCASE("the answer") {
        world.vehicle.losesAcks = true;
        world.arm();
        world.run(10s);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::Done);
    }
    SUBCASE("the order") {
        world.vehicle.loses = isArming;
        world.arm();
        world.run(10s);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::Unknown);
    }
    CHECK(world.arms() == 1);
}

TEST_CASE("arm: to disarm while the check runs ends it: nothing is armed afterwards")
{
    ArmWorld world;
    world.slow = true;
    world.arm();
    world.disarm();
    REQUIRE(world.told.size() >= 1);
    CHECK(world.told[0].how == How::Replaced);
    world.run(2s);
    world.answer();
    world.run(5s);
    CHECK(world.arms() == 0);
    CHECK(world.told.size() == 2);
}

TEST_CASE("arm: a check that was given up does not answer for the next one")
{
    ArmWorld world;
    world.slow = true;
    world.arm();
    const auto old = world.answer;
    world.disarm();
    world.run(1s);
    world.arm();
    old();
    world.run(2s);
    CHECK(world.arms() == 0);
    world.ok = false;
    world.answer();
    world.run(5s);
    CHECK(world.arms() == 0);
    REQUIRE(world.told.size() == 3);
    CHECK(world.told[2].how == How::NotSent);
}

TEST_CASE("arm: not a PX4 in the mode Takeoff: it would take off. Also when it goes there while the check runs")
{
    ArmWorld world(MAV_AUTOPILOT_PX4);
    SUBCASE("before") {
        world.pilot(kPx4Takeoff);
        world.arm();
    }
    SUBCASE("meanwhile") {
        world.slow = true;
        world.arm();
        world.pilot(kPx4Takeoff);
        world.answer();
    }
    world.run(5s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::NotSent);
    CHECK(world.told[0].why.find("Takeoff") != std::string::npos);
    CHECK(world.vehicle.sent.empty());
}

TEST_CASE("takeoff: the steps of each autopilot, each sent once, also when all answers are lost")
{
    for (const uint8_t autopilot : {MAV_AUTOPILOT_ARDUPILOTMEGA, MAV_AUTOPILOT_PX4}) {
        for (const bool acks : {true, false}) {
            CAPTURE(int(autopilot));
            CAPTURE(acks);
            ArmWorld world(autopilot);
            world.vehicle.losesAcks = !acks;
            world.takeoff(12);
            world.run(15s);
            REQUIRE(world.told.size() == 1);
            CHECK(world.told[0].how == How::Done);
            CHECK(world.vehicle.flights == 1);
            CHECK(world.checked == 1);
            CHECK(world.arms() == 1);
            CHECK(world.count(kTakeoff) == 1);
            std::vector<uint16_t> order;
            for (const auto &one : world.vehicle.sent) {
                if (one.command == kTakeoff) {
                    if (world.isPx4()) {                    // above the sea, and where it stands
                        CHECK(one.param7 == doctest::Approx(500.1));
                        CHECK(std::isnan(one.param5));
                        CHECK(std::isnan(one.param6));
                    } else {
                        CHECK(one.param7 == 12);
                    }
                }
                if (order.empty() || order.back() != one.command) {
                    order.push_back(one.command);
                }
            }
            CHECK(order == (world.isPx4() ? std::vector<uint16_t>{kTakeoff, kArm} : std::vector<uint16_t>{kMode, kArm, kTakeoff}));
        }
    }
}

TEST_CASE("takeoff: the pilot chooses another mode before it is armed: it is not armed (#226)")
{
    for (const uint8_t autopilot : {MAV_AUTOPILOT_ARDUPILOTMEGA, MAV_AUTOPILOT_PX4}) {
        for (const bool acks : {true, false}) {
            CAPTURE(int(autopilot));
            CAPTURE(acks);
            ArmWorld world(autopilot);
            world.vehicle.losesAcks = !acks;
            SUBCASE("while the check runs") {
                world.slow = true;
                world.takeoff();
                world.run(1s);
                world.pilot(pilots(world));
                world.answer();
            }
            SUBCASE("after the vehicle has accepted ours, and before a heartbeat has shown it") {
                world.vehicle.beats = false;
                world.takeoff();
                world.run(100ms);
                REQUIRE((world.vehicle.mode == kPx4Takeoff || world.vehicle.mode == 4));
                world.vehicle.mode = pilots(world);
                world.vehicle.beats = true;
            }
            SUBCASE("in the same moment in which we see it") {
                const uint32_t ours = world.isPx4() ? kPx4Takeoff : 4;
                world.vehicle.beats = false;                // but what is said here
                world.takeoff();
                world.run(200ms);
                REQUIRE(world.vehicle.mode == ours);
                world.pilot(ours);
                world.pilot(pilots(world));
            }
            SUBCASE("before the order comes, which is lost") {
                world.vehicle.loses = [](const auto &command) { return command.command == kTakeoff || command.command == kMode; };
                world.takeoff();
                world.run(100ms);
                world.pilot(pilots(world));
            }
            world.run(20s);
            CHECK(world.arms() == 0);
            CHECK(!world.vehicle.armed);
            CHECK(world.vehicle.flights == 0);
            CHECK(world.vehicle.mode == pilots(world));     // and it stays his
            REQUIRE(world.told.size() == 1);
            CHECK(world.told[0].how != How::Done);
        }
    }
}

TEST_CASE("takeoff: the user orders something else before it is armed: it is not armed")
{
    for (const uint8_t autopilot : {MAV_AUTOPILOT_ARDUPILOTMEGA, MAV_AUTOPILOT_PX4}) {
        for (const bool disarms : {true, false}) {
            CAPTURE(int(autopilot));
            CAPTURE(disarms);
            ArmWorld world(autopilot);
            world.vehicle.there = world.vehicle.back = 100ms;
            SUBCASE("while the check runs") { world.slow = true; }
            SUBCASE("after the first step") {}
            world.takeoff();
            world.run(50ms);
            if (disarms) {
                world.disarm();
            } else {
                world.setMode("land");
            }
            if (world.slow) {
                world.answer();
            }
            world.run(15s);
            CHECK(world.arms() == 0);
            CHECK(world.vehicle.flights == 0);
            CHECK(world.vehicle.mode != kPx4Takeoff);
            REQUIRE(world.told.size() == 2);
            CHECK(world.told[0].how == How::Replaced);
            CHECK(world.told[1].how == How::Done);
        }
    }
}

TEST_CASE("takeoff of a PX4 that breaks off: it does not stay in the mode Takeoff")
{
    ArmWorld world(MAV_AUTOPILOT_PX4);
    How expected = How::Unknown;
    SUBCASE("the arming is refused") {
        world.vehicle.answers = {MAV_RESULT_ACCEPTED, MAV_RESULT_TEMPORARILY_REJECTED};
        expected = How::Refused;
    }
    SUBCASE("the arming is lost") { world.vehicle.loses = isArming; }
    SUBCASE("the takeoff comes when nobody waits for it any more") {
        world.vehicle.loses = [](const auto &command) { return command.command == kTakeoff; };
        world.after(4s, [&world]() { world.vehicle.mode = kPx4Takeoff; });
    }
    world.takeoff();
    world.run(20s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == expected);
    CHECK(world.vehicle.mode == px4(4, 3));
    CHECK(world.count(kMode) == 1);
    CHECK(world.arms() <= 1);
    CHECK(world.vehicle.flights == 0);
    CHECK(world.happened.empty());
}

TEST_CASE("takeoff of a PX4 that breaks off: Hold does not come through, or somebody arms it")
{
    ArmWorld world(MAV_AUTOPILOT_PX4);
    world.vehicle.loses = [](const auto &command) { return command.command == kMode || command.command == kArm; };
    world.takeoff();
    SUBCASE("it is said that it takes off with the next arming") {
        world.run(60s);
        CHECK(world.count(kMode) == 5);
        REQUIRE(world.happened.size() == 1);
        CHECK(world.happened[0].kind == Event::Kind::StaysInTakeoff);
    }
    SUBCASE("somebody arms it: it flies, and is not sent to Hold any more") {
        while (world.count(kMode) == 0 && world.now < dh::Engine::Time{1000s} + 10min) {
            world.run(10ms);
        }
        const int before = world.count(kMode);
        world.vehicle.armed = true;
        world.beat(world.vehicle);
        world.run(60s);
        CHECK(world.count(kMode) == before);
    }
}

TEST_CASE("disarmed, and the user breaks off his takeoff while the arming is on its way: it arms all the same, and that is said")
{
    // What he wants is known from the order that is open, not from the vehicle that is armed
    for (const uint8_t autopilot : {MAV_AUTOPILOT_ARDUPILOTMEGA, MAV_AUTOPILOT_PX4}) {
        for (const auto trip : {100ms, 300ms, 600ms}) {
            for (const int how : {0, 1, 2}) {
                CAPTURE(int(autopilot));
                CAPTURE(trip.count());
                CAPTURE(how);
                ArmWorld world(autopilot);
                world.vehicle.armed = true;
                world.run(1s);
                world.disarm();
                while (world.told.empty()) {
                    world.run(20ms);
                }
                REQUIRE(world.told[0].how == How::Done);
                world.vehicle.there = world.vehicle.back = trip;
                world.takeoff();
                for (int i = 0; i < 1000 && world.arms() == 0; ++i) {
                    world.run(10ms);
                }
                REQUIRE(world.arms() == 1);
                REQUIRE(!world.vehicle.armed);
                if (how == 0) {
                    world.setMode(world.isPx4() ? "position" : "loiter");
                } else if (how == 1) {
                    world.commands.newer(1, "the user has chosen something else");
                } else {
                    world.commands.newer(1, "the user has chosen something else");
                    world.run(20ms);
                    world.arm();                            // and arms himself, while that one is still open
                }
                world.run(8s);
                CHECK(std::count_if(world.happened.begin(), world.happened.end(),
                                    [](const Event &event) { return event.kind == Event::Kind::ArmedAgain; }) == 1);
            }
        }
    }
}

TEST_CASE("disarmed, and the arming of a takeoff that was broken off gets lost: an old one that arms it then is said")
{
    for (const auto pause : {0ms, 300ms, 600ms, 900ms, 1200ms, 1500ms, 1800ms, 2100ms, 2400ms}) {
        CAPTURE(pause.count());
        ArmWorld world;
        world.vehicle.armed = true;
        world.run(1s);
        world.disarm();
        while (world.told.empty()) {
            world.run(10ms);
        }
        world.vehicle.loses = [](const auto &command) { return command.command == kArm; };
        world.takeoff();
        for (int i = 0; i < 1000 && world.arms() == 0; ++i) {
            world.run(10ms);
        }
        REQUIRE(world.arms() == 1);
        world.commands.newer(1, "the user has chosen something else");
        world.run(pause);
        world.vehicle.armed = true;
        world.beat(world.vehicle);
        world.run(3s);
        REQUIRE(world.happened.size() == 1);
        CHECK(world.happened[0].kind == Event::Kind::ArmedAgain);
    }
}

namespace {
/// Disarmed by the user, who then wants to take off and breaks it off while the arming is on its way
struct BrokenOffWorld : ArmWorld
{
    dh::Engine::Time until{};                   ///< so long an arming counts as an old one that comes late

    explicit BrokenOffWorld(std::chrono::milliseconds way, std::chrono::milliseconds pause = 0ms)
    {
        vehicle.armed = true;
        run(1s);
        vehicle.there = vehicle.back = way;
        disarm();
        while (told.empty()) {
            run(10ms);
        }
        until = now + 2 * trip.wait(1);
        run(pause);
        takeoff();
        for (int i = 0; i < 1000 && arms() == 0; ++i) {
            run(10ms);
        }
        commands.newer(1, "the user has chosen something else");
    }
    bool seenArmed() const { return std::ranges::any_of(changes, [](const Event &event) { return event.kind == Event::Kind::ArmedChanged && event.armed; }); }
};
} // namespace

TEST_CASE("the arming of a takeoff that was broken off is seen once, and then the link is bad: it is said all the same")
{
    for (const auto way : {100ms, 300ms}) {
        CAPTURE(way.count());
        BrokenOffWorld world(way);
        REQUIRE(world.arms() == 1);
        world.changes.clear();
        for (int i = 0; i < 1000 && !world.seenArmed(); ++i) {
            world.run(10ms);
        }
        REQUIRE(world.seenArmed());
        world.vehicle.beats = false;
        world.vehicle.loses = [](const auto &) { return true; };
        world.later.clear();
        world.run(5s);
        REQUIRE(world.happened.size() == 1);
        CHECK(world.happened[0].kind == Event::Kind::ArmedAgain);
    }
}

TEST_CASE("the arming of a takeoff that was broken off is seen after the time for an old one: it is not called one")
{
    int inTime = 0, late = 0;
    for (auto pause = 0ms; pause <= 3000ms; pause += 100ms) {
        CAPTURE(pause.count());
        BrokenOffWorld world(300ms, pause);
        world.changes.clear();
        for (int i = 0; i < 1000 && !world.seenArmed(); ++i) {
            world.run(10ms);
        }
        REQUIRE(world.seenArmed());
        const auto left = world.until - world.now;
        world.run(5s);
        if (left > 50ms) {
            ++inTime;
            CHECK(world.happened.size() == 1);
        } else if (left < -50ms) {
            ++late;
            CHECK(world.happened.empty());
        }
    }
    CHECK(inTime > 0);
    CHECK(late > 0);
}

TEST_CASE("a takeoff was broken off, and the check of the next order runs when its arming comes: it is not the one that the user waits for")
{
    BrokenOffWorld world(300ms);
    world.slow = true;
    world.arm();
    world.run(3s);
    CHECK(world.vehicle.armed);
    CHECK(world.arms() == 1);
    REQUIRE(world.happened.size() == 1);
    CHECK(world.happened[0].kind == Event::Kind::ArmedAgain);
}

TEST_CASE("takeoff: refused at once")
{
    ArmWorld world(MAV_AUTOPILOT_PX4);
    std::string why;
    Reason reason{};
    float height = 10;
    SUBCASE("no height") { height = 0; why = "height"; reason = Reason::WrongHeight; }
    SUBCASE("no number") { height = NAN; why = "height"; reason = Reason::WrongHeight; }
    SUBCASE("armed") { world.vehicle.armed = true; world.beat(world.vehicle); why = "armed"; reason = Reason::ArmedAlready; }
    SUBCASE("in the mode Takeoff already") { world.pilot(kPx4Takeoff); why = "Takeoff"; reason = Reason::InModeTakeoff; }
    SUBCASE("a plane") { world.vehicle.type = MAV_TYPE_FIXED_WING; world.beat(world.vehicle); why = "multicopter"; reason = Reason::OnlyMulticopter; }
    SUBCASE("how high it stands is not known") { world.run(10s); why = "above the sea"; reason = Reason::SeaLevelUnknown; }
    SUBCASE("the check") { world.ok = false; why = "changed by somebody else"; reason = Reason::CheckFailed; }
    world.takeoff(height);
    world.run(5s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::NotSent);
    CAPTURE(world.told[0].why);
    CHECK(world.told[0].why.find(why) != std::string::npos);
    CHECK(world.told[0].why.reason == reason);
    CHECK(world.vehicle.sent.empty());
}

TEST_CASE("takeoff: ArduCopter is armed, and then refuses to take off: that it stays armed is told, also when it says why")
{
    ArmWorld world;
    world.vehicle.answers = {MAV_RESULT_ACCEPTED, MAV_RESULT_ACCEPTED, MAV_RESULT_FAILED};
    world.takeoff();
    world.run(10s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Refused);
    CHECK(world.vehicle.armed);
    CHECK(world.told[0].leftArmed);

    ArmWorld before;
    before.vehicle.answers = {MAV_RESULT_ACCEPTED, MAV_RESULT_FAILED};
    before.takeoff();
    before.run(10s);
    REQUIRE(before.told.size() == 1);
    CHECK(!before.vehicle.armed);
    CHECK(!before.told[0].leftArmed);
}

TEST_CASE("takeoff: the pilot chooses another mode when it is armed already: that it stays armed is told, and not when it is disarmed")
{
    ArmWorld world;
    bool armed = true;
    SUBCASE("armed") {
        world.vehicle.loses = [](const auto &command) { return command.command == kTakeoff; };
    }
    SUBCASE("not armed yet") {
        armed = false;
        world.vehicle.loses = [](const auto &command) { return command.command == kArm; };
    }
    world.takeoff();
    for (int i = 0; i < 300 && (armed ? world.count(kTakeoff) : world.arms()) == 0; ++i) {
        world.run(10ms);
    }
    world.run(300ms);
    REQUIRE(world.vehicle.armed == armed);
    world.pilot(5);
    world.run(1s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Replaced);
    CHECK(world.told[0].why.reason == Reason::OtherMode);
    CHECK(world.told[0].leftArmed == armed);
}

TEST_CASE("takeoff: armed, but it does not leave the ground: that is not done")
{
    ArmWorld world;
    world.vehicle.loses = [](const auto &command) { return command.command == kTakeoff; };
    world.takeoff();
    world.run(60s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::Unknown);
    CHECK(world.told[0].why.find("armed") != std::string::npos);
    CHECK(world.count(kTakeoff) == 1);
}

TEST_CASE("a mode that was not sent does not take the watch for the pilot from the return that is still open")
{
    bool other = false;
    SUBCASE("control: only the return") {}
    SUBCASE("with a loiter that was NotSent") { other = true; }
    VehicleWorld world;
    world.vehicle.beats = false;
    world.run(10s);
    world.loseModes();
    world.setMode("rtl");
    CHECK(world.count(kMode) == 1);
    if (other) {
        world.setMode("loiter");
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::NotSent);
    }
    world.run(500ms);
    world.vehicle.mode = 5;                     // the pilot
    world.vehicle.beats = true;
    world.vehicle.loses = {};
    world.run(60s);
    CHECK(world.count(kMode) == 1);
    CHECK(world.vehicle.mode == 5);
}

TEST_CASE("to disarm ends the repetition of any other mode at once")
{
    VehicleWorld world;
    world.loseModes();
    world.setMode("auto");
    world.run(1s);
    world.disarm();
    world.run(60s);
    CHECK(world.count(kMode) == 1);
    REQUIRE(world.told.size() == 2);
    CHECK(world.told[0].how == How::Done);
    CHECK(world.told[1].how == How::Replaced);
    CHECK(world.told[1].why != "");
}

TEST_CASE("to disarm does not stop a return or a landing that is open: in the air it is refused, and then nothing would be done")
{
    for (const char *name : {"rtl", "land"}) {
        CAPTURE(name);
        VehicleWorld world;
        world.vehicle.armed = true;
        world.run(1s);
        world.loseModes();
        world.setMode(name);
        world.vehicle.answers = {MAV_RESULT_FAILED};
        world.disarm();
        bool pilot = false;
        SUBCASE("sent on, up to 5 times") {}
        SUBCASE("until the pilot chooses another mode") {
            pilot = true;
            world.run(2s);
            world.vehicle.mode = 5;
        }
        const int before = world.count(kMode);
        world.run(60s);
        CHECK(world.count(kMode) == (pilot ? before : 5));
        REQUIRE(world.told.size() == 2);
        CHECK(world.told[0].how == How::Refused);               // to disarm
        CHECK(world.told[1].how == (pilot ? How::Replaced : How::NotDone));
    }
}

TEST_CASE("ArduCopter says in its heartbeat that it is in the air, and nothing else by itself")
{
    VehicleWorld world;
    world.vehicle.armed = true;
    SUBCASE("in the air") { world.vehicle.state = MAV_STATE_ACTIVE; }
    SUBCASE("on the ground") { world.vehicle.state = MAV_STATE_STANDBY; }
    world.run(2s);
    world.vehicle.answers = {MAV_RESULT_FAILED};
    world.disarm();
    world.run(5s);
    REQUIRE(world.told.size() == 1);
    CHECK((world.told[0].why == "the vehicle is in the air") == (world.vehicle.state == MAV_STATE_ACTIVE));
}

TEST_CASE("it is said when the vehicle is armed or changes its mode, and whether by us")
{
    ArmWorld world;
    bool byUs = false;
    SUBCASE("by us") {
        byUs = true;
        world.arm();
        world.run(2s);
        world.setMode("loiter");
        world.run(2s);
        world.disarm();
    }
    SUBCASE("by another one") {
        world.vehicle.armed = true;
        world.run(2s);
        world.vehicle.mode = 5;
        world.run(2s);
        world.vehicle.armed = false;
    }
    world.run(2s);
    REQUIRE(world.changes.size() == 3);
    CHECK(world.changes[0].kind == Event::Kind::ArmedChanged);
    CHECK(world.changes[0].armed);
    CHECK(world.changes[1].kind == Event::Kind::ModeChanged);
    CHECK(world.changes[1].to == 5);
    CHECK(world.changes[2].kind == Event::Kind::ArmedChanged);
    CHECK(!world.changes[2].armed);
    for (const Event &one : world.changes) {
        CHECK(one.byUs == byUs);
    }
    CHECK(world.happened.empty());
}

TEST_CASE("who is told that it was not armed may end the commands")
{
    CommandWorld world;
    auto commands = std::make_unique<dh::Commands>(world.engine, world.trip, [&world]() { return world.now; });
    std::function<void(bool, const std::string &)> say;
    commands->checkBy([&](uint8_t, auto answer) { say = answer; });
    int told = 0;
    const auto ends = [&](const auto &) { ++told; commands.reset(); };
    world.tick = [&]() {
        if (commands) {
            commands->tick();
        }
    };
    world.run(1s);
    SUBCASE("the check says no") { commands->arm(1, ends); say(false, "no"); }
    SUBCASE("the check answers when they are gone") { commands->arm(1, ends); commands.reset(); say(true, ""); ++told; }
    SUBCASE("another command") { commands->takeoff(1, 10, ends); commands->rtl(1, [](const auto &) {}); }
    SUBCASE("the pilot") { commands->takeoff(1, 10, ends); world.vehicle.mode = 5; }
    world.run(3s);
    CHECK(!commands);
    CHECK(told == 1);
}

namespace {
/// The check says only once what has changed: what it has read is what is known from then on
struct ConfirmWorld : ArmWorld
{
    std::vector<std::string> changed{"RTL_ALT: 30 -> 10"};

    explicit ConfirmWorld(uint8_t autopilot = MAV_AUTOPILOT_ARDUPILOTMEGA) : ArmWorld(autopilot)
    {
        commands.checkBy([this](uint8_t, auto say) {
            answer = [this, say]() { say(ok, ok ? "" : "no", std::exchange(changed, {})); };
            if (!slow) {
                answer();
            }
        });
    }
    void arm(bool takesOff, const std::vector<std::string> &agreed = {})
    {
        takesOff ? commands.takeoff(1, 10, done, agreed) : commands.arm(1, done, agreed);
        take();
        run(8s);
    }
};
} // namespace

TEST_CASE("to arm: what has changed must be confirmed first, however often it is ordered")
{
    for (const bool takesOff : {false, true}) {
        CAPTURE(takesOff);
        const std::vector<std::string> all{"RTL_ALT: 30 -> 10"};
        ConfirmWorld world;
        for (int times = 0; times < 3; ++times) {
            world.told.clear();
            world.arm(takesOff);
            REQUIRE(world.told.size() == 1);
            CHECK(world.told[0].how == How::NotSent);
            CHECK(world.told[0].why.find(all[0]) != std::string::npos);
            CHECK(world.told[0].toConfirm == all);
        }
        CHECK(world.vehicle.sent.empty());
        world.told.clear();
        world.arm(takesOff, all);
        CHECK(world.arms() == 1);
        REQUIRE(!world.told.empty());
        CHECK(world.told[0].how != How::NotSent);
        CHECK(world.told[0].toConfirm.empty());
    }
}

TEST_CASE("to arm: who has agreed to one change has not agreed to another one")
{
    ConfirmWorld world;
    const std::string first = "RTL_ALT: 30 -> 10";
    const std::string second = "RTL_ALT: 10 -> 5";
    world.arm(false);
    world.changed = {second};
    world.told.clear();
    world.arm(false, {first});
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::NotSent);
    CHECK(world.told[0].toConfirm == std::vector<std::string>{first, second});
    CHECK(world.arms() == 0);
    world.told.clear();
    world.arm(false, {second, first, "something else"});
    CHECK(world.arms() == 1);
}

TEST_CASE("to arm: a change is not forgotten when the check says no, or answers when nobody waits for it any more")
{
    ConfirmWorld world;
    SUBCASE("it says no") {
        world.ok = false;
        world.arm(false);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].why == "no");
        CHECK(world.told[0].toConfirm.size() == 1);
        world.ok = true;
    }
    SUBCASE("the user has disarmed meanwhile") {
        world.slow = true;
        world.arm(false);
        world.disarm();
        world.run(2s);
        world.answer();
        world.slow = false;
    }
    world.told.clear();
    world.arm(false);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::NotSent);
    CHECK(world.told[0].toConfirm.size() == 1);
    CHECK(world.arms() == 0);
}

TEST_CASE("to arm: a check that never answers does not stop the next one, and does not arm when it does answer")
{
    for (const bool takesOff : {false, true}) {
        CAPTURE(takesOff);
        ConfirmWorld world;
        world.changed.clear();
        world.slow = true;
        world.arm(takesOff);
        CHECK(world.told.empty());
        world.run(40s);
        CHECK(world.told.empty());                  // over a slow radio the whole list of a PX4 takes its time
        world.run(20s);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::NotSent);
        CHECK(world.told[0].why != "");
        const auto late = world.answer;
        late();
        world.run(5s);
        CHECK(world.vehicle.sent.empty());
        world.slow = false;
        world.arm(takesOff);
        CHECK(world.arms() == 1);
    }
}

TEST_CASE("somebody else in the program orders something newer: nothing older is repeated, and nothing is armed any more")
{
    SUBCASE("a mode that is still being repeated") {
        VehicleWorld world;
        world.loseModes();
        world.commands.rtl(1, world.done);
        world.run(4s);
        const int before = world.count(kMode);
        REQUIRE(before >= 2);
        REQUIRE(before < 5);
        world.commands.newer(1, "to fly to a place");
        world.run(60s);
        CHECK(world.count(kMode) == before);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::Replaced);
        CHECK(world.told[0].why == "to fly to a place");
    }
    SUBCASE("a mode that is done: the next one is no return to the old one") {
        VehicleWorld world;
        world.vehicle.mode = 4;
        world.run(2s);
        world.commands.rtl(1, world.done);
        world.run(1s);
        REQUIRE(world.vehicle.mode == 6);
        world.commands.newer(1, "to fly to a place");
        world.vehicle.mode = 4;
        world.run(5s);
        CHECK(world.happened.empty());
    }
    SUBCASE("to arm and to take off, while they are checked") {
        for (const bool takesOff : {false, true}) {
            CAPTURE(takesOff);
            ConfirmWorld world;
            world.changed.clear();
            world.slow = true;
            world.arm(takesOff);
            REQUIRE(world.told.empty());
            world.commands.newer(1, "the emergency stop");
            REQUIRE(world.told.size() == 1);
            CHECK(world.told[0].how == How::Replaced);
            CHECK(world.told[0].why == "the emergency stop");
            world.answer();
            world.run(20s);
            CHECK(world.vehicle.sent.empty());
        }
    }
    SUBCASE("a disarm goes on") {
        VehicleWorld world;
        world.vehicle.armed = true;
        world.run(1s);
        int lost = 0;
        world.vehicle.loses = [&lost](const auto &command) { return command.command == kArm && lost++ < 2; };
        world.disarm();
        world.commands.newer(1, "to fly to a place");
        world.run(20s);
        CHECK(!world.vehicle.armed);
    }
    SUBCASE("a vehicle that nobody has ordered anything") {
        VehicleWorld world;
        world.commands.newer(1, "to fly to a place");
        world.commands.newer(77, "to fly to a place");
        world.run(5s);
        CHECK(world.told.empty());
        CHECK(world.vehicle.sent.empty());
    }
}

namespace {
/// The check reads the parameters first, and then the plan
struct ReadingWorld : ConfirmWorld
{
    std::optional<dh::Commands::Reading> reads{{.known = 412, .count = 969}};

    ReadingWorld() : ConfirmWorld(MAV_AUTOPILOT_PX4)
    {
        changed.clear();
        slow = true;
        commands.readingBy([this](uint8_t) { return reads; });
    }
    /// One that has come before comes again
    void param()
    {
        speak([this](mavlink_message_t &message) {
            mavlink_param_value_t values{};
            values.param_count = 969;
            values.param_type = MAV_PARAM_TYPE_REAL32;
            strncpy(values.param_id, "MPC_XY_VEL_MAX", sizeof(values.param_id));
            (void) mavlink_msg_param_value_encode_status(1, 1, &vehicle.status, &message, &values);
        });
    }
};
} // namespace

TEST_CASE("to arm: while the parameters are read, 10 s without any of them end the check")
{
    for (const bool takesOff : {false, true}) {
        CAPTURE(takesOff);
        ReadingWorld world;
        world.arm(takesOff);                        // and 8 s
        CHECK(world.told.empty());
        world.run(3s);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::NotSent);
        CHECK(world.told[0].why.find("412 of 969") != std::string::npos);
        world.answer();
        world.run(5s);
        CHECK(world.vehicle.sent.empty());
        world.slow = false;
        world.height();                             // a takeoff needs a new one
        world.arm(takesOff);
        CHECK(world.arms() == 1);
    }
}

TEST_CASE("to arm: while parameters come the check goes on, also when they are repeated, but not longer than before")
{
    ReadingWorld world;
    world.arm(false);
    for (int i = 0; i < 5; ++i) {
        world.param();
        CHECK(world.told.empty());
        world.run(9s);
    }
    CHECK(world.told.empty());                      // 53 s
    world.param();
    SUBCASE("60 s are the end") {
        world.run(8s);
        REQUIRE(world.told.size() == 1);
        CHECK(world.told[0].how == How::NotSent);
        CHECK(world.vehicle.sent.empty());
    }
    SUBCASE("the answer comes in time") {
        world.run(5s);
        world.answer();
        world.run(2s);
        CHECK(world.arms() == 1);
    }
}

TEST_CASE("to arm: the plan is read after the parameters, and none of them comes then: that does not end the check")
{
    ReadingWorld world;
    world.arm(false);
    world.param();
    world.reads.reset();
    world.run(30s);
    CHECK(world.told.empty());
    SUBCASE("the plan is there") {
        world.answer();
        world.run(2s);
        CHECK(world.arms() == 1);
    }
    SUBCASE("they are read once more: the 10 s begin anew") {
        world.reads = {.known = 0, .count = 969};
        world.run(9s);
        CHECK(world.told.empty());
        world.run(2s);
        CHECK(world.told.size() == 1);
    }
}

TEST_CASE("to arm: how many parameters are read is known while they are read for it, and only then")
{
    ReadingWorld world;
    CHECK(!world.commands.reading(1));
    world.arm(false);
    REQUIRE(world.commands.reading(1));
    CHECK(world.commands.reading(1)->known == 412);
    CHECK(world.commands.reading(1)->count == 969);
    world.param();
    world.reads->known = 700;
    world.run(1s);
    REQUIRE(world.commands.reading(1));
    CHECK(world.commands.reading(1)->known == 700);
    CHECK(!world.commands.reading(2));
    SUBCASE("then the plan") {
        world.reads.reset();
        world.run(1s);
    }
    SUBCASE("it is armed") {
        world.answer();
        world.run(1s);
        CHECK(world.arms() == 1);
    }
    CHECK(!world.commands.reading(1));
}

TEST_CASE("takeoff of a PX4 that breaks off: it is looked after for 30 s, as the app does")
{
    ArmWorld world(MAV_AUTOPILOT_PX4);
    world.vehicle.loses = [](const auto &command) { return command.command == kTakeoff; };
    world.takeoff();
    while (world.told.empty() && world.now < dh::Engine::Time{1000s} + 10min) {
        world.run(10ms);
    }
    REQUIRE(world.told.size() == 1);
    bool back = true;
    SUBCASE("the command comes 25 s later") { world.run(25s); }
    SUBCASE("somebody chooses it 35 s later: that is not ours") { world.run(35s); back = false; }
    world.vehicle.mode = kPx4Takeoff;
    world.run(5s);
    CHECK(world.vehicle.mode == (back ? px4(4, 3) : kPx4Takeoff));
    CHECK(world.count(kMode) == (back ? 1 : 0));
    CHECK(world.arms() == 0);
}

TEST_CASE("takeoff of a PX4 that breaks off: what the user orders while it is brought back is repeated as always")
{
    ArmWorld world(MAV_AUTOPILOT_PX4);
    world.vehicle.loses = [](const auto &command) { return command.command == kMode || command.command == kArm; };
    world.takeoff();
    while (world.count(kMode) == 0 && world.now < dh::Engine::Time{1000s} + 10min) {
        world.run(10ms);
    }
    REQUIRE(world.count(kMode) == 1);
    const auto armed = [&world]() {
        world.vehicle.armed = true;
        world.beat(world.vehicle);
        world.run(50ms);
    };
    SUBCASE("before it is armed") {
        world.setMode("rtl");
        armed();
    }
    SUBCASE("after it is armed") {
        armed();
        world.setMode("rtl");
    }
    world.run(60s);
    CHECK(world.count(kMode) == 1 + 5);
}

// #292: with Q_MAV_TYPE 2 the HEARTBEAT of a QuadPlane is that of a quadrotor

namespace {

const std::vector<std::pair<uint32_t, std::string>> kPlaneModes{{0, "Manual"}, {1, "Circle"}, {2, "Stabilize"}, {6, "FBWB"}, {11, "RTL"}};
const std::vector<std::pair<uint32_t, std::string>> kCopterModes{{27, "Auto RTL"}, {3, "Auto"}, {0, "Stabilize"}, {6, "RTL"}};

/// A vehicle that was not heard yet, until it has been asked
struct NamesWorld : VehicleWorld
{
    explicit NamesWorld(std::vector<std::pair<uint32_t, std::string>> says, uint8_t autopilot = MAV_AUTOPILOT_ARDUPILOTMEGA)
        : VehicleWorld(autopilot)
    {
        commands.checkBy([](uint8_t, const dh::Commands::Answer &answer) { answer(true, ""); });
        comesAs(std::move(says));
    }
    /// It is lost, and then there is one with these modes
    void comesAs(std::vector<std::pair<uint32_t, std::string>> says)
    {
        vehicle.beats = false;
        run(10s);
        REQUIRE(engine.vehicle(1)->lost);
        vehicle.says = std::move(says);
        vehicle.askedModes.clear();
        vehicle.beats = true;
        run(5s);
        vehicle.sent.clear();
        told.clear();
    }
};

} // namespace

TEST_CASE("names of modes: a plane that calls itself a quadrotor gets no mode and is not armed, but it is disarmed")
{
    NamesWorld world(kPlaneModes);
    CHECK(world.commands.modes(1).empty());
    for (const char *name : {"rtl", "land", "loiter", "guided"}) {
        world.setMode(name);
    }
    world.commands.arm(1, world.done);
    world.commands.takeoff(1, 10, world.done);
    world.run(5s);
    REQUIRE(world.told.size() == 6);
    for (const auto &one : world.told) {
        CHECK(one.how == How::NotSent);
        CHECK(one.why == "this is not the kind of vehicle that it says: the vehicle calls its mode 0 \"Manual\", and for this kind of vehicle it is \"Stabilize\"");
    }
    CHECK(world.vehicle.sent.empty());
    world.vehicle.armed = true;
    world.run(2s);
    world.disarm();
    world.run(1s);
    CHECK(!world.vehicle.armed);
}

TEST_CASE("names of modes: one answer is enough, and an ArduCopter flies as before")
{
    NamesWorld world(kCopterModes);
    CHECK(world.vehicle.askedModes == std::vector<int>{1});
    CHECK(!world.commands.modes(1).empty());
    world.setMode("rtl");
    world.run(1s);
    CHECK(world.vehicle.mode == 6);
    world.run(60s);
    CHECK(world.vehicle.askedModes.size() == 1);

    // A number that the table does not have says nothing: the next one is asked for
    NamesWorld script({{100, "Of a script"}, {101, "Another"}, {6, "FBWB"}});
    CHECK(script.vehicle.askedModes == std::vector<int>{1, 2, 3});
    CHECK(script.commands.modes(1).empty());
    NamesWorld only({{100, "Of a script"}});
    CHECK(only.vehicle.askedModes == std::vector<int>{1});
    CHECK(!only.commands.modes(1).empty());
}

TEST_CASE("names of modes: who does not answer is asked five times, and can be brought home all the time")
{
    NamesWorld world({});
    world.setMode("rtl");
    world.run(1s);
    CHECK(world.vehicle.mode == 6);
    world.run(60s);
    CHECK(world.vehicle.askedModes.size() == 5);

    // The first questions are lost
    int lost = 0;
    NamesWorld late({});
    late.vehicle.loses = [&lost](const auto &command) { return command.command == MAV_CMD_REQUEST_MESSAGE && command.param1 == float(MAVLINK_MSG_ID_AVAILABLE_MODES) && ++lost <= 2; };
    late.comesAs(kPlaneModes);
    CHECK(lost == 3);
    CHECK(late.commands.modes(1).empty());
}

TEST_CASE("names of modes: the answer comes while it is being armed. It is not armed")
{
    NamesWorld world({});
    world.run(20s);
    std::optional<dh::Commands::Answer> check;
    world.commands.checkBy([&check](uint8_t, const dh::Commands::Answer &answer) { check = answer; });
    world.commands.arm(1, world.done);
    world.vehicle.says = kPlaneModes;
    world.nameMode(1);
    world.run(100ms);
    REQUIRE(check);
    (*check)(true, "");
    world.run(5s);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how == How::NotSent);
    CHECK(world.count(kArm) == 0);
}

TEST_CASE("names of modes: a mode that was ordered before the answer came is not sent any more")
{
    NamesWorld world({});
    world.run(20s);
    world.loseModes();
    world.setMode("rtl");
    world.run(100ms);
    REQUIRE(world.count(kMode) == 1);
    world.vehicle.says = kPlaneModes;
    world.nameMode(1);
    world.run(60s);
    CHECK(world.count(kMode) == 1);
    REQUIRE(world.told.size() == 1);
    CHECK(world.told[0].how != How::Done);
}

TEST_CASE("names of modes: another vehicle with the same id is asked again")
{
    NamesWorld world(kPlaneModes);
    REQUIRE(world.commands.modes(1).empty());
    world.vehicle.beats = false;
    world.run(10s);
    CHECK(world.commands.modes(1).empty());             // still: nobody knows better
    world.comesAs(kCopterModes);
    CHECK(!world.commands.modes(1).empty());
    world.comesAs(kPlaneModes);
    CHECK(world.commands.modes(1).empty());
}

TEST_CASE("names of modes: one that was wrong and is back is asked on, seldom, until it answers")
{
    NamesWorld world(kPlaneModes);
    world.comesAs({});                                  // it may be a copter now, and the link is bad
    world.run(60s);
    CHECK(world.commands.modes(1).empty());             // nobody knows better
    CHECK(world.vehicle.askedModes.size() >= 9);
    CHECK(world.vehicle.askedModes.size() <= 12);
    world.vehicle.says = kCopterModes;
    world.run(11s);
    CHECK(!world.commands.modes(1).empty());
}

TEST_CASE("names of modes: a PX4 is not asked, its VTOL has a MAV_TYPE of its own")
{
    NamesWorld world({{px4(4, 3), "Hold"}}, MAV_AUTOPILOT_PX4);
    CHECK(world.vehicle.askedModes.empty());
    CHECK(!world.commands.modes(1).empty());
}

TEST_SUITE_END();
