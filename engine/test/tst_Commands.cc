#include <doctest.h>

#include "Commands.h"
#include "FakeCommands.h"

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
    std::vector<Event> happened;
    dh::Commands::Done done = [this](const auto &result) { told.push_back(result); };

    explicit VehicleWorld(uint8_t autopilot = MAV_AUTOPILOT_ARDUPILOTMEGA)
    {
        tick = [this]() { commands.tick(); };
        commands.onEvent([this](const Event &event) { happened.push_back(event); });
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
        world.sender->stop(1, kMode, "something newer");
        world.run(50ms);
        world.wire->takes = true;
    }
    SUBCASE("it waits for its turn") {
        world.vehicle.losesAcks = true;
        for (uint16_t number = 0; number < 4; ++number) {
            world.sender->send({.systemId = 1, .command = uint16_t(MAV_CMD_DO_SET_SERVO + number)}, [](const auto &) {});
        }
        world.order(mode(6));
        world.sender->stop(1, kMode, "something newer");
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

TEST_CASE("the way to the vehicle seems deaf: to disarm and to return are sent all the same, for they may arrive")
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

TEST_SUITE_END();
