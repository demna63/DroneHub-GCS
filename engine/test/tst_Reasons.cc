#include <doctest.h>

#include <cstring>
#include <optional>
#include <string>

#include "Fake.h"
#include "Reasons.h"

using namespace fake;

namespace {

using Said = std::vector<dh::Reasons::Reason>;

// As measured, docs/B10_VEHICLE_PLAN_ka.md: 50 letters, and the rest
const std::string kPx4Text = "Arming denied: Resolve system health failures first\t";
const std::string kPx4First = kPx4Text.substr(0, 50);
const std::string kPx4Rest = kPx4Text.substr(50);
const std::string kGps = "Preflight: GPS fix too low";
const std::string kBattery = "Arm: Battery 1 below minimum arming voltage";

/// One vehicle that refuses, and who asks it for its checks
struct ReasonsWorld : World
{
    std::shared_ptr<Wire> wire;
    Vehicle vehicle;
    std::vector<dh::Reasons::Ended> checks;         ///< asked for, in their order
    std::unique_ptr<dh::Reasons> reasons = std::make_unique<dh::Reasons>(
        engine, [this](uint8_t systemId, dh::Reasons::Ended ended) {
            CHECK(systemId == 1);
            checks.push_back(std::move(ended));
        },
        [this]() { return now; });
    std::optional<Said> said;
    int times = 0;
    int watch = 0;
    dh::Transport::Peer textsFrom = dh::Transport::kOnly;

    explicit ReasonsWorld(uint8_t autopilot = MAV_AUTOPILOT_ARDUPILOTMEGA)
    {
        vehicle.autopilot = autopilot;
        wire = link().first;
        wire->handler->received(vehicle.heartbeat());
    }
    void run(std::chrono::milliseconds time)
    {
        for (auto passed = 0ms; passed < time; passed += 100ms) {
            pass(100ms, {});
            if ((passed + 100ms) % 1000ms == 0ms) {
                wire->handler->received(vehicle.heartbeat());
            }
            reasons->tick();
        }
    }
    void text(const std::string &words, uint16_t id = 0, uint8_t piece = 0, uint8_t severity = MAV_SEVERITY_CRITICAL)
    {
        mavlink_statustext_t values{};
        values.severity = severity;
        REQUIRE(words.size() <= sizeof(values.text));
        std::memcpy(values.text, words.data(), words.size());
        values.id = id;
        values.chunk_seq = piece;
        mavlink_message_t message{};
        (void) mavlink_msg_statustext_encode_status(vehicle.systemId, vehicle.componentId, &vehicle.status, &message, &values);
        wire->handler->received(Vehicle::bytes(message), textsFrom);
    }
    void sends() { watch = reasons->watch(1); }
    void refuses()
    {
        reasons->refused(watch, [this](const Said &found) {
            said = found;
            ++times;
        });
    }
    /// The only reason
    std::string only() const
    {
        REQUIRE(said);
        REQUIRE(said->size() == 1);
        CHECK(said->front().whole);
        return said->front().text;
    }
};

} // namespace

TEST_CASE("reasons: a text before the answer, with it, and 1 s after it")
{
    for (const auto when : {-500ms, 0ms, 1000ms}) {
        CAPTURE(when.count());
        ReasonsWorld world;
        world.sends();
        world.run(100ms);
        if (when < 0ms) {
            world.text(kBattery);
            world.run(-when);
        }
        world.refuses();
        if (when >= 0ms) {
            world.run(when);
            world.text(kBattery);
        }
        world.run(2000ms);
        CHECK(world.only() == kBattery);
        CHECK(world.times == 1);
        CHECK(world.checks.empty());                // ArduPilot has said it by itself
    }
}

TEST_CASE("reasons: they are told 1.5 s after the answer, not before: another text may come")
{
    ReasonsWorld world;
    world.sends();
    world.text(kBattery);
    world.refuses();
    world.run(1400ms);
    CHECK(world.times == 0);
    world.text("Arm: Compass not calibrated");
    world.run(100ms);
    REQUIRE(world.said);
    REQUIRE(world.said->size() == 2);
    CHECK(world.said->at(0).text == kBattery);
    CHECK(world.said->at(1).text == "Arm: Compass not calibrated");
    world.run(5000ms);
    CHECK(world.times == 1);
}

TEST_CASE("reasons: pieces are joined in their order, whatever the order in which they come, and copies change nothing")
{
    const std::string piece1(50, 'a'), piece2(50, 'b'), piece3 = "the end";
    const std::vector<std::vector<int>> orders{{0, 1, 2}, {2, 1, 0}, {1, 2, 0}, {2, 0, 1}, {0, 0, 1, 2, 1, 2, 0}};
    for (const auto &order : orders) {
        ReasonsWorld world;
        world.sends();
        world.refuses();
        for (const int number : order) {
            world.text(number == 0 ? piece1 : number == 1 ? piece2 : piece3, 7, uint8_t(number));
            world.run(100ms);
        }
        world.run(2000ms);
        CHECK(world.only() == piece1 + piece2 + piece3);
    }
}

TEST_CASE("reasons: the pieces of two texts are not mixed")
{
    ReasonsWorld world;
    world.sends();
    world.refuses();
    world.text(std::string(50, 'a'), 7, 0);
    world.text(std::string(50, 'b'), 8, 0);
    world.text("8", 8, 1);
    world.text("7", 7, 1);
    world.run(2000ms);
    REQUIRE(world.said);
    REQUIRE(world.said->size() == 2);
    CHECK(world.said->at(0).text == std::string(50, 'a') + "7");
    CHECK(world.said->at(1).text == std::string(50, 'b') + "8");
}

TEST_CASE("reasons: a lost piece is seen")
{
    const std::string pieces[] = {std::string(50, 'a'), std::string(50, 'b'), "the end"};
    const std::string expected[] = {"[...]" + pieces[1] + pieces[2], pieces[0] + "[...]" + pieces[2], pieces[0] + pieces[1] + "[...]"};
    for (int lost = 0; lost < 3; ++lost) {
        CAPTURE(lost);
        ReasonsWorld world;
        world.sends();
        world.refuses();
        for (int number = 0; number < 3; ++number) {
            if (number != lost) {
                world.text(pieces[number], 7, uint8_t(number));
            }
        }
        world.run(2000ms);
        REQUIRE(world.said);
        REQUIRE(world.said->size() == 1);
        CHECK(world.said->front().text == expected[lost]);
        CHECK(!world.said->front().whole);
    }
}

TEST_CASE("reasons: an empty last piece ends a text of exactly 50 letters, and one without a number needs none")
{
    ReasonsWorld world;
    world.sends();
    world.refuses();
    world.text(std::string(50, 'a'), 7, 0);
    world.text("", 7, 1);
    world.text(std::string(50, 'b'));
    world.run(2000ms);
    REQUIRE(world.said);
    REQUIRE(world.said->size() == 2);
    CHECK(world.said->at(0).text == std::string(50, 'a'));
    CHECK(world.said->at(0).whole);
    CHECK(world.said->at(1).text == std::string(50, 'b'));
    CHECK(world.said->at(1).whole);
}

TEST_CASE("reasons: after a restart the vehicle uses the same number for another text")
{
    ReasonsWorld world;
    world.text(std::string(50, 'a'), 1, 0);
    world.text("old", 1, 1);
    world.run(1000ms);
    world.sends();
    world.refuses();
    world.text(std::string(50, 'b'), 1, 0);
    world.text("new", 1, 1);
    world.run(2000ms);
    CHECK(world.only() == std::string(50, 'b') + "new");
}

TEST_CASE("reasons: texts of another time do not count, nor their late pieces and copies")
{
    ReasonsWorld world;
    world.text("PreArm: Battery 1 below minimum arming voltage");
    world.text(kPx4First, 7, 0);
    world.text("PreArm: Compass not healthy", 8, 0);
    world.run(300ms);
    world.sends();
    world.text(kPx4Rest, 7, 1);
    world.text("PreArm: Compass not healthy", 8, 0);
    world.text(kBattery);
    world.refuses();
    world.run(1500ms);
    CHECK(world.only() == kBattery);
    world.text("PreArm: Battery 1 below minimum arming voltage");       // too late
    world.run(2000ms);
    CHECK(world.times == 1);
}

TEST_CASE("reasons: only warnings and worse, only of the autopilot of this vehicle; each once, unchanged")
{
    ReasonsWorld world;
    world.sends();
    world.refuses();
    world.text("Arming motors", 0, 0, MAV_SEVERITY_INFO);
    world.text("a notice", 0, 0, MAV_SEVERITY_NOTICE);
    world.vehicle.componentId = MAV_COMP_ID_CAMERA;
    world.text("no card");
    world.vehicle.componentId = MAV_COMP_ID_AUTOPILOT1;
    world.vehicle.systemId = 2;
    world.wire->handler->received(world.vehicle.heartbeat());
    world.text("of the other one");
    world.vehicle.systemId = 1;
    world.text("  as it \xff is\t", 0, 0, MAV_SEVERITY_WARNING);
    world.text("  as it \xff is\t", 0, 0, MAV_SEVERITY_WARNING);
    world.run(2000ms);
    CHECK(world.only() == "  as it \xff is\t");
}

TEST_CASE("reasons: PX4 is asked for its checks once for each refusal, and at once")
{
    ReasonsWorld world(MAV_AUTOPILOT_PX4);
    for (int refusal = 1; refusal <= 2; ++refusal) {
        world.said.reset();
        world.sends();
        world.text(kPx4First, uint16_t(10 * refusal), 0);
        world.text(kPx4Rest, uint16_t(10 * refusal), 1);
        world.refuses();
        REQUIRE(int(world.checks.size()) == refusal);
        world.run(1000ms);
        world.text(kGps, uint16_t(10 * refusal + 1), 0, MAV_SEVERITY_WARNING);
        world.checks.back()(true);
        world.run(1400ms);
        CHECK(!world.said);                         // 1.5 s after the answer to the question
        world.run(100ms);
        REQUIRE(world.said);
        REQUIRE(world.said->size() == 2);
        CHECK(world.said->at(0).text == kPx4Text);
        CHECK(world.said->at(1).text == kGps);
        world.run(5000ms);
        CHECK(int(world.checks.size()) == refusal);
        CHECK(world.times == refusal);
    }
}

TEST_CASE("reasons: PX4 does not answer the question for its checks: the general text stays")
{
    ReasonsWorld world(MAV_AUTOPILOT_PX4);
    world.sends();
    world.refuses();
    world.run(1000ms);                              // PX4 just after its start
    world.text(kPx4First, 7, 0);
    world.text(kPx4Rest, 7, 1);
    world.run(4000ms);
    CHECK(!world.said);                             // still being asked
    REQUIRE(world.checks.size() == 1);
    world.checks[0](false);
    world.run(100ms);
    CHECK(world.only() == kPx4Text);
}

TEST_CASE("reasons: the answer to the question is lost, but not what the checks have found")
{
    ReasonsWorld world(MAV_AUTOPILOT_PX4);
    world.sends();
    world.refuses();
    world.run(3000ms);
    world.text(kGps, 8, 0, MAV_SEVERITY_WARNING);
    world.run(1500ms);
    REQUIRE(world.checks.size() == 1);
    world.checks[0](false);
    world.run(100ms);
    CHECK(world.only() == kGps);
}

TEST_CASE("reasons: ArduPilot has said nothing: it is asked for its checks once, after 1.5 s")
{
    ReasonsWorld world;
    world.sends();
    world.text("Arming motors", 0, 0, MAV_SEVERITY_INFO);
    world.refuses();
    world.run(1400ms);
    CHECK(world.checks.empty());
    world.run(100ms);
    REQUIRE(world.checks.size() == 1);
    CHECK(!world.said);
    world.text("PreArm: Mode requires mission");
    world.checks[0](true);
    world.run(5000ms);
    CHECK(world.only() == "PreArm: Mode requires mission");
    CHECK(world.checks.size() == 1);
}

TEST_CASE("reasons: none has come")
{
    for (const bool accepted : {true, false}) {
        CAPTURE(accepted);
        ReasonsWorld world;
        world.sends();
        world.refuses();
        world.run(1500ms);
        REQUIRE(world.checks.size() == 1);
        world.checks[0](accepted);
        if (accepted) {
            world.run(1400ms);
            CHECK(!world.said);
        }
        world.run(100ms);                           // ArduPilot refuses the question in the air: nothing to wait for
        REQUIRE(world.said);
        CHECK(world.said->empty());
        CHECK(world.times == 1);
    }
}

TEST_CASE("reasons: the question is over before it returns")
{
    ReasonsWorld world(MAV_AUTOPILOT_PX4);
    int asked = 0;
    world.reasons = std::make_unique<dh::Reasons>(world.engine, [&](uint8_t, dh::Reasons::Ended ended) {
        ++asked;
        ended(false);                               // the link has not taken it
    }, [&]() { return world.now; });
    world.sends();
    world.text(kPx4First, 7, 0);
    world.text(kPx4Rest, 7, 1);
    world.refuses();
    CHECK(asked == 1);
    CHECK(!world.said);
    world.run(1500ms);
    CHECK(world.only() == kPx4Text);
}

TEST_CASE("reasons: a dropped one is not told, and an answer that comes after the end changes nothing")
{
    ReasonsWorld world(MAV_AUTOPILOT_PX4);
    world.sends();
    world.refuses();
    world.reasons->drop(world.watch);
    REQUIRE(world.checks.size() == 1);
    world.checks[0](true);
    world.run(5000ms);
    CHECK(world.times == 0);

    world.sends();
    world.refuses();
    REQUIRE(world.checks.size() == 2);
    world.reasons.reset();
    world.checks[1](true);
    world.text(kGps);
    CHECK(world.times == 0);
}

TEST_CASE("reasons: who is told may send the next command at once")
{
    ReasonsWorld world;
    world.sends();
    world.text(kBattery);
    int next = 0, told = 0;
    world.reasons->refused(world.watch, [&](const Said &) {
        ++told;
        next = world.reasons->watch(1);
        world.reasons->refused(next, [&](const Said &) { ++told; });
        world.reasons->drop(world.watch);
    });
    world.run(1500ms);
    CHECK(told == 1);
    CHECK(next != 0);
    world.text("Arm: RTL mode not armable");
    world.run(1500ms);
    CHECK(told == 2);
}

TEST_CASE("reasons: two are ready at the same time, and who is told of the first one drops the second one")
{
    ReasonsWorld world;
    int first = 0, second = 0;
    const int one = world.reasons->watch(1), other = world.reasons->watch(1);
    world.text(kBattery);
    SUBCASE("drops it") {
        world.reasons->refused(one, [&](const Said &) { ++first; world.reasons->drop(other); });
    }
    SUBCASE("ends the whole object") {
        world.reasons->refused(one, [&](const Said &) { ++first; world.reasons.reset(); });
    }
    world.reasons->refused(other, [&](const Said &) { ++second; });
    world.now += 1500ms;
    world.reasons->tick();
    CHECK(first == 1);
    CHECK(second == 0);
}

TEST_CASE("reasons: two that nothing was said about, and the question for the first one drops the second one or ends the object")
{
    ReasonsWorld world;
    int asked = 0, told = 0, other = 0;
    bool all = false;
    world.reasons = std::make_unique<dh::Reasons>(world.engine, [&](uint8_t, dh::Reasons::Ended) {
        ++asked;
        all ? world.reasons.reset() : world.reasons->drop(other);
    }, [&]() { return world.now; });
    SUBCASE("drops it") {}
    SUBCASE("ends the whole object") { all = true; }
    const int one = world.reasons->watch(1);
    other = world.reasons->watch(1);
    world.reasons->refused(one, [&](const Said &) { ++told; });
    world.reasons->refused(other, [&](const Said &) { ++told; });
    world.now += 1500ms;
    world.reasons->tick();
    CHECK(asked == 1);
    CHECK(told == 0);
}

TEST_CASE("reasons: a vehicle that never stops talking: only so many texts are kept, and the reason is among them")
{
    ReasonsWorld world;
    for (int i = 0; i < 1000; ++i) {
        world.text("before " + std::to_string(i));
    }
    world.run(100ms);
    world.sends();
    world.text(kBattery);
    world.refuses();
    for (int i = 0; i < 1000; ++i) {
        world.text("after " + std::to_string(i));
        world.text(std::string(50, 'a'), uint16_t(i + 1), 0);
    }
    world.run(2000ms);
    REQUIRE(world.said);
    CHECK(world.said->front().text == kBattery);
    CHECK(world.said->size() <= 200);

    // The other vehicle has a place of its own
    world.vehicle.systemId = 2;
    world.wire->handler->received(world.vehicle.heartbeat());
    Said other;
    world.reasons->refused(world.reasons->watch(2), [&](const Said &found) { other = found; });
    world.text(kBattery);
    world.now += 1500ms;
    world.reasons->tick();
    REQUIRE(other.size() == 1);
    CHECK(other.front().text == kBattery);
}

TEST_CASE("reasons: a text from another address than the one of the vehicle does not count")
{
    ReasonsWorld world;
    world.sends();
    world.textsFrom = 2;
    world.text("of somebody with the same id");
    world.textsFrom = dh::Transport::kOnly;
    world.text(kBattery);
    world.refuses();
    world.run(2000ms);
    CHECK(world.only() == kBattery);
}

TEST_CASE("reasons: an old text is forgotten: the same one with the same number is a new one then, and no copy")
{
    ReasonsWorld world;
    world.text(std::string(50, 'a'), 1, 0);
    world.text("the end", 1, 1);
    world.run(11s);
    world.sends();
    world.text(std::string(50, 'a'), 1, 0);
    world.text("the end", 1, 1);
    world.refuses();
    world.run(2000ms);
    CHECK(world.only() == std::string(50, 'a') + "the end");
}

TEST_CASE("reasons: a second refusal of the same command, and a second end of the same question, change nothing")
{
    ReasonsWorld world(MAV_AUTOPILOT_PX4);
    world.sends();
    world.text(kGps, 3);
    world.refuses();
    world.run(1000ms);
    int second = 0;
    world.reasons->refused(world.watch, [&](const Said &) { ++second; });
    CHECK(world.checks.size() == 1);
    world.checks[0](true);
    world.run(1000ms);
    world.reasons->refused(world.watch, [&](const Said &) { ++second; });
    world.checks[0](true);
    world.run(400ms);
    CHECK(!world.said);
    world.run(100ms);                               // 1.5 s after the first end
    CHECK(world.only() == kGps);
    world.checks[0](true);
    world.run(5000ms);
    CHECK(world.times == 1);
    CHECK(second == 0);
    CHECK(world.checks.size() == 1);
}

TEST_CASE("reasons: the first text of PX4 after its start has the number 0, and comes in pieces like any other")
{
    for (const bool lost : {false, true}) {
        for (const bool turned : {false, true}) {
            CAPTURE(lost);
            CAPTURE(turned);
            ReasonsWorld world(MAV_AUTOPILOT_PX4);
            world.sends();
            if (turned && !lost) {
                world.text(kPx4Rest, 0, 1);
            }
            world.text(kPx4First, 0, 0);
            if (!turned && !lost) {
                world.text(kPx4Rest, 0, 1);
            }
            world.refuses();
            world.checks.back()(false);
            world.run(2000ms);
            REQUIRE(world.said);
            REQUIRE(world.said->size() == 1);
            CHECK(world.said->front().text == (lost ? kPx4First + "[...]" : kPx4Text));
            CHECK(world.said->front().whole == !lost);
        }
    }
}

TEST_CASE("reasons: what found no room is not lost in silence: the vehicle has said something")
{
    for (const bool copies : {false, true}) {
        for (const bool late : {false, true}) {
            CAPTURE(copies);
            CAPTURE(late);
            ReasonsWorld world;
            world.sends();                              // nobody answers this one
            for (int i = 0; i < 200; ++i) {
                world.text(copies ? "Preflight: again" : "Preflight: " + std::to_string(i));
            }
            world.run(500ms);
            world.sends();
            if (!late) {
                world.text(kBattery);
            }
            world.refuses();
            if (late) {
                world.run(1000ms);
                world.text(kBattery);
            }
            world.run(2000ms);
            if (!world.checks.empty()) {                // nothing that can be read: its checks may say it again
                world.checks.front()(true);
                world.run(2000ms);
            }
            REQUIRE(world.said);
            REQUIRE(world.said->size() == 1);
            CHECK(world.said->front().text == "[...]");
            CHECK_FALSE(world.said->front().whole);
            CHECK(world.times == 1);
        }
    }
}

TEST_CASE("reasons: what the checks have said is not lost in silence either, when it comes late and finds no room")
{
    ReasonsWorld world;
    world.sends();                                      // nobody answers this one, so its texts are kept
    for (int i = 0; i < 200; ++i) {
        world.text("Preflight: " + std::to_string(i));
    }
    world.run(100ms);
    world.sends();
    world.refuses();
    world.run(1700ms);
    REQUIRE(world.checks.size() == 1);
    REQUIRE(!world.said);
    world.run(300ms);
    world.text(kBattery);                               // later than the texts of the answer itself
    world.checks.front()(true);
    world.run(2000ms);
    REQUIRE(world.said);
    REQUIRE(world.said->size() == 1);
    CHECK(world.said->front().text == "[...]");
    CHECK_FALSE(world.said->front().whole);
}

TEST_CASE("reasons: only a refusal whose own text was lost says that something is missing")
{
    ReasonsWorld world;
    world.sends();
    const int first = world.watch;
    world.text(kGps);
    for (int i = 0; i < 199; ++i) {
        world.text("Preflight: " + std::to_string(i));
    }
    world.run(100ms);
    world.sends();
    const int second = world.watch;
    world.refuses();
    world.run(1600ms);                                  // it is over, and nothing was said in its time
    REQUIRE(world.checks.size() == 1);
    world.checks.front()(false);
    world.now += 100ms;
    world.text(kBattery);                               // too late for it, but not for the first one
    world.run(100ms);
    REQUIRE(world.said);
    CHECK(world.said->empty());
    CHECK(first != second);

    world.said.reset();
    world.watch = first;
    world.refuses();
    world.run(1600ms);
    REQUIRE(world.said);
    REQUIRE(world.said->size() == 200);                 // no more than otherwise, with what says that there were more
    CHECK(world.said->front().text == kGps);
    CHECK(world.said->front().whole);
    CHECK(world.said->back().text == "[...]");
    CHECK_FALSE(world.said->back().whole);

    world.said.reset();                                 // and the next one begins anew
    world.sends();
    world.text(kBattery);
    world.refuses();
    world.run(1600ms);
    CHECK(world.only() == kBattery);
}

TEST_CASE("reasons: what of one vehicle found no room says nothing about the refusal of another one")
{
    ReasonsWorld world;
    world.sends();
    for (int i = 0; i < 201; ++i) {
        world.text("Preflight: " + std::to_string(i));
    }
    world.vehicle.systemId = 2;
    world.wire->handler->received(world.vehicle.heartbeat());
    const int other = world.reasons->watch(2);
    world.text(kBattery);
    world.vehicle.systemId = 1;
    world.text(kGps);                                   // no room for this one
    Said found;
    world.reasons->refused(other, [&](const Said &reasons) { found = reasons; });
    world.now += 1500ms;
    world.reasons->tick();
    REQUIRE(found.size() == 1);
    CHECK(found.front().text == kBattery);
    CHECK(found.front().whole);
}
