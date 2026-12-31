#include <doctest.h>

#include "FakeParams.h"

using namespace fake;
using State = dh::Params::State;
using ArmCheck = dh::Params::ArmCheck;

namespace {
constexpr uint8_t kFloat = MAV_PARAM_TYPE_REAL32, kInt = MAV_PARAM_TYPE_INT32;
const std::string kHash = "_HASH_CHECK";

uint32_t bitsOf(float value) { return std::bit_cast<uint32_t>(value); }

/// As ArduCopter 4.7.3 calls them
const std::vector<std::string> kNames{
    "FS_THR_ENABLE", "FS_THR_VALUE", "FS_GCS_ENABLE", "FS_EKF_ACTION", "BATT_FS_LOW_ACT", "BATT_FS_CRT_ACT", "BATT_LOW_VOLT",
    "BATT_CRT_VOLT", "FENCE_ENABLE", "FENCE_TYPE", "FENCE_ACTION", "FENCE_ALT_MAX", "FENCE_RADIUS", "RTL_ALT_M", "ARMING_SKIPCHK"};

ParamVehicle copter(const std::vector<std::string> &names = kNames)
{
    ParamVehicle vehicle(MAV_AUTOPILOT_ARDUPILOTMEGA, 60);
    for (const std::string &name : names) {
        vehicle.table.push_back({name, kFloat, bitsOf(3.f)});
    }
    return vehicle;
}

ParamVehicle px4()
{
    ParamVehicle vehicle(MAV_AUTOPILOT_PX4, 300);
    vehicle.table[7] = {"P0007", kInt, uint32_t(-5)};
    vehicle.table.push_back({"CAL_BARO0_OFF", kFloat, bitsOf(0.25f)});
    vehicle.notInHash.insert("CAL_BARO0_OFF");
    vehicle.hashIsReal = true;
    return vehicle;
}

float number(const std::optional<dh::Params::Param> &param)
{
    REQUIRE(param);
    return std::get<float>(param->value.value);
}

/// Its list is read, and it counts what is asked for after that
struct CheckWorld : ParamWorld
{
    std::vector<dh::Params::Changed> said;
    std::vector<ArmCheck> results;
    std::chrono::milliseconds took{};

    explicit CheckWorld(ParamVehicle made) : ParamWorld(std::move(made))
    {
        REQUIRE(load().state == State::Complete);
        run(1s);
        forget();
        params.onChanged([this](const auto &change) { said.push_back(change); });
    }
    void forget()
    {
        vehicle.names.clear();
        vehicle.reads.clear();
        vehicle.sets.clear();
        vehicle.lists = 0;
        said.clear();
        mostAtOnce = 0;
    }
    ParamVehicle::Entry &entry(const std::string &name)
    {
        return *std::find_if(vehicle.table.begin(), vehicle.table.end(), [&](const auto &one) { return one.name == name; });
    }
    void says(const std::string &name, float value)
    {
        auto one = entry(name);
        one.bits = bitsOf(value);
        const auto at = uint16_t(vehicle.px4() ? &entry(name) - vehicle.table.data() : 65535);
        wire->handler->received(Vehicle::bytes(vehicle.value(one, at, uint16_t(vehicle.table.size()))));
    }
    float has(const std::string &name) const { return std::get<float>(params.list(1).at(name).value.value); }
    size_t asked(const std::string &name) const { return size_t(std::count(vehicle.names.begin(), vehicle.names.end(), name)); }
    void begin() { params.checkBeforeArm(1, [this](const ArmCheck &result) { results.push_back(result); }); }
    ArmCheck ends(size_t which = 1)
    {
        for (took = 0ms; took < 60s && results.size() < which; took += 100ms) {
            step();
        }
        REQUIRE(results.size() == which);
        const ArmCheck result = results.back();
        run(1s);
        CHECK(results.size() == which);         // once
        CHECK(vehicle.sets.empty());
        return result;
    }
    ArmCheck check()
    {
        begin();
        return ends(results.size() + 1);
    }
    /// All answers about this one are lost
    void loses(const std::string &name)
    {
        toApp = [name](const auto &message) { return !(message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == name); };
    }
};

using Names = std::vector<std::string>;

/// It is not ok, and nothing was asked for
void checkRefused(const CheckWorld &world, const ArmCheck &result, const std::string &why)
{
    CHECK_FALSE(result.ok);
    CHECK_MESSAGE(result.why.find(why) != std::string::npos, result.why);
    CHECK_FALSE(result.confirm);
    CHECK(world.vehicle.names.empty());
    CHECK(world.vehicle.lists == 0);
}
} // namespace

TEST_CASE("before arming, ArduPilot: the important ones are asked for by their names, once, and are the same")
{
    CheckWorld world(copter());
    const ArmCheck result = world.check();
    CHECK(result.ok);
    CHECK_FALSE(result.confirm);
    CHECK(result.why.empty());
    CHECK(result.changed.empty());
    CHECK(result.notChecked.empty());
    CHECK(result.absent.empty());
    CHECK(std::multiset<std::string>(world.vehicle.names.begin(), world.vehicle.names.end()) == std::multiset<std::string>(kNames.begin(), kNames.end()));
    CHECK(world.mostAtOnce <= 10);
    CHECK(world.vehicle.lists == 0);
    CHECK(world.said.empty());
}

TEST_CASE("before arming, ArduPilot: another value of which nobody has heard is found, put right and has to be confirmed")
{
    CheckWorld world(copter());
    for (const std::string &name : kNames) {
        CAPTURE(name);
        world.forget();
        const float before = world.has(name);
        world.entry(name).bits = bitsOf(before + 4.f);          // not a word
        world.run(2s);
        REQUIRE(world.has(name) == before);
        const ArmCheck result = world.check();
        CHECK(result.ok);
        CHECK(result.confirm);
        REQUIRE(result.changed.size() == 1);
        CHECK(result.changed[0].name == name);
        CHECK(number(result.changed[0].before) == before);
        CHECK(number(result.changed[0].now) == before + 4.f);
        CHECK(world.has(name) == before + 4.f);
        REQUIRE(world.said.size() == 1);
        CHECK(world.said[0].name == name);
        CHECK(number(world.said[0].before) == before);
        CHECK(number(world.said[0].now) == before + 4.f);
        CHECK_FALSE(world.check().confirm);                     // it is in the list now
    }
    CHECK(world.right());
}

TEST_CASE("before arming, ArduPilot: one does not answer. It is asked as often as always, and the check says which one")
{
    CheckWorld world(copter());
    world.loses("FENCE_ACTION");
    const ArmCheck result = world.check();
    CHECK_FALSE(result.ok);
    CHECK_FALSE(result.confirm);
    CHECK(result.notChecked == Names{"FENCE_ACTION"});
    CHECK_MESSAGE(result.why.find("could not be checked: FENCE_ACTION") != std::string::npos, result.why);
    CHECK(world.asked("FENCE_ACTION") == 5);
    CHECK(world.asked("FENCE_TYPE") == 1);
    CHECK(world.took >= 7500ms);
    CHECK(world.took <= 9s);
}

TEST_CASE("before arming, ArduPilot: one does not answer and another one has changed: both are said")
{
    CheckWorld world(copter());
    world.loses("FS_THR_VALUE");
    world.entry("RTL_ALT_M").bits = bitsOf(60.f);
    const ArmCheck result = world.check();
    CHECK_FALSE(result.ok);
    CHECK(result.notChecked == Names{"FS_THR_VALUE"});
    CHECK(result.confirm);
    REQUIRE(result.changed.size() == 1);
    CHECK(result.changed[0].name == "RTL_ALT_M");
    CHECK(world.has("RTL_ALT_M") == 60.f);
}

TEST_CASE("before arming, ArduPilot: the first four answers are lost, the fifth is enough")
{
    CheckWorld world(copter());
    int lost = 0;
    world.entry("FS_GCS_ENABLE").bits = bitsOf(1.f);
    world.toApp = [&](const auto &message) {
        return !(message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "FS_GCS_ENABLE" && ++lost <= 4);
    };
    const ArmCheck result = world.check();
    CHECK(result.ok);
    CHECK(result.confirm);
    CHECK(world.asked("FS_GCS_ENABLE") == 5);
    CHECK(world.has("FS_GCS_ENABLE") == 1.f);
}

TEST_CASE("before arming, ArduPilot: older names, and parameters that this vehicle does not have")
{
    Names names = kNames;
    std::replace(names.begin(), names.end(), std::string("RTL_ALT_M"), std::string("RTL_ALT"));
    std::replace(names.begin(), names.end(), std::string("ARMING_SKIPCHK"), std::string("ARMING_CHECK"));
    std::erase_if(names, [](const std::string &name) { return name.starts_with("BATT_"); });       // BATT_MONITOR is 0
    CheckWorld world(copter(names));
    world.entry("RTL_ALT").bits = bitsOf(6000.f);
    world.entry("ARMING_CHECK").bits = bitsOf(0.f);
    const ArmCheck result = world.check();
    CHECK(result.ok);
    CHECK(result.changed.size() == 2);
    CHECK(result.absent == Names{"BATT_FS_LOW_ACT", "BATT_FS_CRT_ACT", "BATT_LOW_VOLT", "BATT_CRT_VOLT"});
    CHECK(std::multiset<std::string>(world.vehicle.names.begin(), world.vehicle.names.end()) == std::multiset<std::string>(names.begin(), names.end()));
}

TEST_CASE("before arming, ArduPilot: not one of them is there. Nothing has been checked, and it is not ok")
{
    CheckWorld world(copter({}));
    const ArmCheck result = world.check();
    checkRefused(world, result, "has none of the parameters");
    CHECK(result.absent.size() == kNames.size());
}

TEST_CASE("before arming, ArduPilot: another station changes one during the check")
{
    CheckWorld world(copter());
    world.loses("FENCE_ACTION");                // it takes long enough
    world.begin();
    world.run(2s);
    world.entry("FENCE_RADIUS").bits = bitsOf(20.f);
    world.says("FENCE_RADIUS", 20.f);
    world.run(500ms);
    world.toApp = [](const auto &) { return 1; };
    const ArmCheck result = world.ends();
    CHECK(result.ok);
    CHECK(result.confirm);
    REQUIRE(result.changed.size() == 1);
    CHECK(result.changed[0].name == "FENCE_RADIUS");
    CHECK(world.said.size() == 1);
}

TEST_CASE("before arming, ArduPilot: what was written just before, and a late old value: the vehicle has the new one")
{
    CheckWorld world(copter());
    bool written = false;
    world.params.write(1, {{"FENCE_ALT_MAX", 50.f}}, [&](const auto &all) { written = all[0].how == dh::Params::Written::How::Written; });
    world.run(500ms);
    REQUIRE(written);
    world.forget();
    int late = 0;
    world.toApp = [&](const auto &message) {    // it comes first, and seems to be the answer
        if (message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "FENCE_ALT_MAX" && ++late == 1) {
            world.says("FENCE_ALT_MAX", 3.f);
            return 0;
        }
        return 1;
    };
    const ArmCheck result = world.check();
    CHECK(late > 1);
    CHECK_MESSAGE(result.ok, result.why);
    CHECK_FALSE(result.confirm);
    CHECK(world.has("FENCE_ALT_MAX") == 50.f);
    CHECK(world.said.empty());
}

TEST_CASE("before arming, ArduPilot: what was written just before is changed by another station right after the answer")
{
    CheckWorld world(copter());
    world.params.write(1, {{"ARMING_SKIPCHK", 0.f}}, [](const auto &) {});       // the last one that is asked for
    world.run(500ms);
    REQUIRE(world.has("ARMING_SKIPCHK") == 0.f);
    world.forget();
    bool changed = false;
    int steps = 0;
    world.order = [&](auto &coming) {
        if (changed && ++steps <= 10) {         // it is asked about that value, and the answer does not come at once
            coming.clear();
            return;
        }
        const auto answer = std::find_if(coming.begin(), coming.end(), [](const auto &one) {
            return one.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(one) == "ARMING_SKIPCHK";
        });
        if (answer != coming.end() && !std::exchange(changed, true)) {
            world.entry("ARMING_SKIPCHK").bits = bitsOf(-1.f);
            coming.push_back(world.vehicle.value(world.entry("ARMING_SKIPCHK"), 65535, uint16_t(world.vehicle.table.size())));
        }
    };
    const ArmCheck result = world.check();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK(result.confirm);
    CHECK(world.has("ARMING_SKIPCHK") == -1.f);
}

TEST_CASE("before arming, ArduPilot: the answers about one contradict each other every time. It is not ok")
{
    CheckWorld world(copter());
    world.params.write(1, {{"FENCE_ALT_MAX", 50.f}}, [](const auto &) {});
    world.run(500ms);
    REQUIRE(world.has("FENCE_ALT_MAX") == 50.f);
    world.forget();
    int answers = 0;
    world.toApp = [&](const auto &message) {
        if (message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "FENCE_ALT_MAX" && ++answers % 2 == 1) {
            world.says("FENCE_ALT_MAX", 3.f);
            return 0;
        }
        return 1;
    };
    const ArmCheck result = world.check();
    CHECK_FALSE(result.ok);
    CHECK(result.notChecked == Names{"FENCE_ALT_MAX"});
    CHECK_MESSAGE(result.why.find("keeps changing") != std::string::npos, result.why);
    CHECK(answers == 6);
}

TEST_CASE("before arming, ArduPilot: the list is read again during the check. What was asked before that does not count")
{
    CheckWorld world(copter());
    world.toApp = [](const auto &message) {     // only the answers, not the one of the list
        return !(message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "FENCE_ACTION" && mavlink_msg_param_value_get_param_index(&message) == 65535);
    };
    world.begin();
    const auto began = world.now;
    world.run(2s);
    world.vehicle.insert(5, {{"NEW", kFloat, bitsOf(1.f)}});
    world.entry("RTL_ALT_M").bits = bitsOf(60.f);
    world.says("P0001", 1.5f);                  // there are more of them now
    world.run(300ms);
    REQUIRE(world.status().state == State::Loading);
    while (world.now - began < 7800ms) {        // the first question has got no answer until now, and the second one is waiting
        world.step();
    }
    REQUIRE(world.status().state == State::Complete);
    REQUIRE(world.results.empty());
    world.toApp = [](const auto &) { return 1; };
    const ArmCheck result = world.ends();
    CHECK_MESSAGE(result.ok, result.why);
    REQUIRE(result.changed.size() == 1);
    CHECK(result.changed[0].name == "RTL_ALT_M");
    CHECK(world.vehicle.lists == 1);
}

TEST_CASE("before arming, ArduPilot: others change by themselves during the check. Nobody has to confirm that")
{
    CheckWorld world(copter());
    world.begin();
    world.step();
    world.entry("P0003").bits = bitsOf(77.f);
    world.says("P0003", 77.f);
    const ArmCheck result = world.ends();
    CHECK(result.ok);
    CHECK_FALSE(result.confirm);
    CHECK(world.said.size() == 1);
}

TEST_CASE("before arming, PX4: its hash is the one of the list. Nothing else is asked for")
{
    CheckWorld world(px4());
    const ArmCheck result = world.check();
    CHECK(result.ok);
    CHECK_FALSE(result.confirm);
    CHECK(world.vehicle.names == Names{kHash});
    CHECK(world.vehicle.lists == 0);
    CHECK(world.vehicle.reads.empty());
    CHECK(world.took <= 1s);
}

TEST_CASE("before arming, PX4: its hash is another one. The list is read, put right, and what has changed has to be confirmed")
{
    CheckWorld world(px4());
    world.entry("P0050").bits = bitsOf(8.f);
    world.entry("P0060").bits = bitsOf(9.f);
    world.run(2s);
    REQUIRE(world.has("P0050") == 50.5f);
    const ArmCheck result = world.check();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK(result.confirm);
    REQUIRE(result.changed.size() == 2);
    CHECK(result.changed[0].name == "P0050");
    CHECK(number(result.changed[0].before) == 50.5f);
    CHECK(number(result.changed[0].now) == 8.f);
    CHECK(result.changed[1].name == "P0060");
    CHECK(world.vehicle.lists == 1);
    CHECK(world.right());
    CHECK(world.status().state == State::Complete);
    REQUIRE(world.said.size() == 2);
    CHECK(world.said[0].name == "P0050");
    CHECK(number(world.said[0].before) == 50.5f);
    CHECK(number(world.said[0].now) == 8.f);
    world.forget();
    CHECK_FALSE(world.check().confirm);
    CHECK(world.vehicle.lists == 0);
}

TEST_CASE("before arming, PX4: no answer about the hash")
{
    CheckWorld world(px4());
    world.loses(kHash);
    const ArmCheck result = world.check();
    CHECK_FALSE(result.ok);
    CHECK_FALSE(result.confirm);
    CHECK(result.notChecked == Names{kHash});
    CHECK_MESSAGE(result.why.find("could not be checked: _HASH_CHECK") != std::string::npos, result.why);
    CHECK(world.asked(kHash) == 5);
    CHECK(world.took >= 7500ms);
    CHECK(world.vehicle.lists == 0);
}

TEST_CASE("before arming, PX4: the hash is another one also after the list was read. It is read once, and it is not ok")
{
    CheckWorld world(px4());
    world.vehicle.hashIsReal = false;
    const ArmCheck result = world.check();
    CHECK_FALSE(result.ok);
    CHECK(result.notChecked == Names{kHash});
    CHECK_MESSAGE(result.why.find("another hash") != std::string::npos, result.why);
    CHECK(world.vehicle.lists == 1);
}

TEST_CASE("before arming, PX4: others are there since the list was read, and one is not. The list is read, and they are said")
{
    CheckWorld world(px4());
    world.vehicle.insert(20, {{"NEW_A", kFloat, bitsOf(1.f)}, {"NEW_B", kFloat, bitsOf(2.f)}});
    std::erase_if(world.vehicle.table, [](const auto &one) { return one.name == "P0100"; });
    const ArmCheck result = world.check();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK(result.confirm);
    REQUIRE(result.changed.size() == 3);
    CHECK(result.changed[0].name == "NEW_A");
    CHECK_FALSE(result.changed[0].before);
    CHECK(number(result.changed[0].now) == 1.f);
    CHECK(result.changed[2].name == "P0100");
    CHECK(result.changed[2].before);
    CHECK_FALSE(result.changed[2].now);
    CHECK(world.vehicle.lists == 1);
    CHECK(world.right());
}

TEST_CASE("before arming, PX4: only new names. PX4 lists a parameter when something in it has looked for it. They are said, and nobody has to confirm them")
{
    CheckWorld world(px4());
    world.vehicle.insert(20, {{"FW_LND_ANG", kFloat, bitsOf(5.f)}, {"MIS_DIST_1WP", kFloat, bitsOf(10000.f)}});
    const ArmCheck result = world.check();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK_FALSE(result.confirm);
    REQUIRE(result.changed.size() == 2);
    CHECK(result.changed[0].name == "FW_LND_ANG");
    CHECK_FALSE(result.changed[0].before);
    CHECK(number(result.changed[0].now) == 5.f);
    CHECK(result.changed[1].name == "MIS_DIST_1WP");
    CHECK(world.vehicle.lists == 1);
    CHECK(world.right());
}

TEST_CASE("before arming, PX4: a new name, and a value that has changed or is there no more: that has to be confirmed")
{
    for (const bool gone : {false, true}) {
        CAPTURE(gone);
        CheckWorld world(px4());
        world.vehicle.insert(20, {{"NEW_A", kFloat, bitsOf(1.f)}});
        if (gone) {
            std::erase_if(world.vehicle.table, [](const auto &one) { return one.name == "P0100"; });
        } else {
            world.entry("P0100").bits = bitsOf(8.f);
        }
        const ArmCheck result = world.check();
        CHECK_MESSAGE(result.ok, result.why);
        CHECK(result.confirm);
        CHECK(result.changed.size() == 2);
    }
}

TEST_CASE("before arming, PX4: a new name is one of the important ones. It has to be confirmed")
{
    for (const std::string name : {"NAV_RCL_ACT", "COM_LOW_BAT_ACT", "BAT_CRIT_THR", "GF_ACTION", "RTL_RETURN_ALT"}) {
        CAPTURE(name);
        CheckWorld world(px4());
        world.vehicle.insert(20, {{"NEW_A", kFloat, bitsOf(1.f)}, {name, kFloat, bitsOf(2.f)}});
        const ArmCheck result = world.check();
        CHECK_MESSAGE(result.ok, result.why);
        CHECK(result.confirm);
        CHECK(result.changed.size() == 2);
        world.forget();
        CHECK_FALSE(world.check().confirm);                     // it is not new any more
    }
}

TEST_CASE("before arming, PX4: it has counted a flight. That is said, but only what else has changed has to be confirmed")
{
    const std::string count = "COM_FLIGHT_UUID";
    auto vehicle = px4();
    vehicle.table.push_back({count, kInt, 4});
    vehicle.notInHash.insert(count);
    vehicle.table.push_back({"EKF2_SENS_EN", kInt, 1});
    vehicle.table.push_back({"CAL_MAG0_XSCALE", kFloat, bitsOf(1.f)});
    vehicle.notInHash.insert("CAL_MAG0_XSCALE");
    struct Case
    {
        std::string other;      // has changed too. Empty: only the count
        bool confirm;
    };
    // CAL_MAG0_XSCALE is not in the hash either, but it is a calibration that only a person makes
    for (const Case &one : {Case{"", false}, Case{"P0050", true}, Case{"EKF2_SENS_EN", true}, Case{"CAL_MAG0_XSCALE", true}}) {
        CAPTURE(one.other);
        CheckWorld world(vehicle);
        world.entry(count).bits = 5;
        if (!one.other.empty()) {
            world.entry(one.other).bits = world.entry(one.other).type == kInt ? 7 : bitsOf(8.f);
        }
        world.vehicle.insert(20, {{"NEW_A", kFloat, bitsOf(1.f)}});     // the hash is another one: the list is read
        const ArmCheck result = world.check();
        CHECK_MESSAGE(result.ok, result.why);
        CHECK(result.confirm == one.confirm);
        CHECK(result.changed.size() == (one.other.empty() ? 2 : 3));
        const auto said = std::find_if(result.changed.begin(), result.changed.end(), [&](const auto &change) { return change.name == count; });
        REQUIRE(said != result.changed.end());
        CHECK(said->before);
        CHECK(said->now);
        CHECK(world.right());
    }
}

TEST_CASE("before arming, PX4: what it has learned or counted itself is said, but nobody has to confirm it (#295)")
{
    struct Case
    {
        std::string name;
        bool itself;        // PX4 1.18.0 writes it itself: SENS_MAG_AUTOCAL, SENS_IMU_AUTOCAL, SENS_BAR_AUTOCAL, the land detector
        bool whole = false; // a whole number
    };
    for (const Case &one : {Case{"CAL_MAG0_XOFF", true}, Case{"CAL_MAG3_ZOFF", true}, Case{"CAL_ACC1_YOFF", true}, Case{"CAL_GYRO2_ZOFF", true},
                            Case{"CAL_BARO3_OFF", true}, Case{"LND_FLIGHT_T_HI", true, true}, Case{"LND_FLIGHT_T_LO", true, true},
                            Case{"CAL_MAG0_XSCALE", false}, Case{"CAL_ACC0_ZSCALE", false}, Case{"CAL_MAG1_YODIAG", false},
                            Case{"CAL_MAG2_ZCOMP", false}, Case{"SENS_DPRES_OFF", false}, Case{"EKF2_MAG_DECL", false},
                            Case{"COM_MODE0_HASH", false, true}}) {
        for (const bool withAnother : {false, true}) {
            CAPTURE(one.name);
            CAPTURE(withAnother);
            auto vehicle = px4();
            vehicle.table.push_back({one.name, one.whole ? kInt : kFloat, one.whole ? 5 : bitsOf(0.5f)});
            vehicle.notInHash.insert(one.name);
            vehicle.table.push_back({"EKF2_SENS_EN", kInt, 1});
            CheckWorld world(vehicle);
            world.entry(one.name).bits = one.whole ? 6 : bitsOf(0.51f);
            if (withAnother) {
                world.entry("EKF2_SENS_EN").bits = 0;
            }
            world.vehicle.insert(20, {{"NEW_A", kFloat, bitsOf(1.f)}});     // the hash is another one: the list is read
            const ArmCheck result = world.check();
            CHECK_MESSAGE(result.ok, result.why);
            CHECK(result.confirm == (!one.itself || withAnother));
            CHECK(result.changed.size() == (withAnother ? 3 : 2));
            const auto said = std::find_if(result.changed.begin(), result.changed.end(), [&](const auto &change) { return change.name == one.name; });
            REQUIRE(said != result.changed.end());
            CHECK(said->confirm == !one.itself);
            CHECK(said->before);
            CHECK(said->now);
            CHECK(world.right());
        }
    }
}

TEST_CASE("before arming, PX4: an offset that it has learned itself is there no more. That has to be confirmed")
{
    auto vehicle = px4();
    vehicle.table.push_back({"CAL_MAG0_XOFF", kFloat, bitsOf(0.5f)});
    vehicle.notInHash.insert("CAL_MAG0_XOFF");
    CheckWorld world(vehicle);
    world.vehicle.table.pop_back();
    world.vehicle.insert(20, {{"NEW_A", kFloat, bitsOf(1.f)}});
    const ArmCheck result = world.check();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK(result.confirm);
}

TEST_CASE("before arming, PX4: which of the changes have to be confirmed is said for each one")
{
    auto vehicle = px4();
    vehicle.table.push_back({"COM_FLIGHT_UUID", kInt, 1});
    vehicle.notInHash.insert("COM_FLIGHT_UUID");
    vehicle.table.push_back({"EKF2_SENS_EN", kInt, 1});
    CheckWorld world(vehicle);
    world.entry("COM_FLIGHT_UUID").bits = 2;
    world.entry("EKF2_SENS_EN").bits = 0;
    world.vehicle.insert(20, {{"NEW_A", kFloat, bitsOf(1.f)}, {"RTL_RETURN_ALT", kFloat, bitsOf(30.f)}});   // the second is important
    const ArmCheck result = world.check();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK(result.confirm);
    std::vector<std::string> asked, only;
    for (const auto &one : result.changed) {
        (one.confirm ? asked : only).push_back(one.name);
    }
    CHECK(asked == std::vector<std::string>{"EKF2_SENS_EN", "RTL_RETURN_ALT"});
    CHECK(only == std::vector<std::string>{"COM_FLIGHT_UUID", "NEW_A"});
}

TEST_CASE("before arming, PX4: its count of the flights is there no more. That has to be confirmed")
{
    auto vehicle = px4();
    vehicle.table.push_back({"COM_FLIGHT_UUID", kInt, 4});
    vehicle.notInHash.insert("COM_FLIGHT_UUID");
    CheckWorld world(vehicle);
    world.vehicle.table.pop_back();
    world.vehicle.insert(20, {{"NEW_A", kFloat, bitsOf(1.f)}});
    const ArmCheck result = world.check();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK(result.confirm);
}

TEST_CASE("before arming, ArduPilot: an important one that was not there comes while the list is read again. It has to be confirmed")
{
    Names names = kNames;
    std::erase(names, "BATT_LOW_VOLT");
    CheckWorld world(copter(names));
    world.toApp = [](const auto &message) {     // only the answers, not the one of the list
        return !(message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "FENCE_ACTION" && mavlink_msg_param_value_get_param_index(&message) == 65535);
    };
    world.begin();
    world.run(2s);
    world.vehicle.insert(5, {{"BATT_LOW_VOLT", kFloat, bitsOf(10.5f)}, {"NEW", kFloat, bitsOf(1.f)}});
    world.says("P0001", 1.5f);                  // there are more of them now
    world.run(300ms);
    REQUIRE(world.status().state == State::Loading);
    world.toApp = [](const auto &) { return 1; };
    const ArmCheck result = world.ends();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK(result.confirm);
    REQUIRE(result.changed.size() == 1);        // the others of ArduPilot are not said, as before
    CHECK(result.changed[0].name == "BATT_LOW_VOLT");
    CHECK_FALSE(result.changed[0].before);
    CHECK(number(result.changed[0].now) == 10.5f);
    CHECK(result.absent.empty());
}

TEST_CASE("before arming: the vehicle has another number of parameters every time. The list is not read without end")
{
    CheckWorld world(px4());
    int more = 0;
    world.meanwhile = [&]() {                   // each time after a list that was right
        if (world.status().state == State::Complete) {
            world.vehicle.table.push_back({"X" + std::to_string(more++), kFloat, bitsOf(1.f)});
        }
    };
    const ArmCheck result = world.check();
    CHECK_FALSE(result.ok);
    CHECK_MESSAGE(result.why.find("keep changing") != std::string::npos, result.why);
    CHECK(world.took < 30s);
}

TEST_CASE("before arming, PX4: it is armed already and the hash is another one. No list in flight, and it is not ok")
{
    CheckWorld world(px4());
    world.vehicle.armed = true;
    world.run(1500ms);
    world.entry("P0050").bits = bitsOf(8.f);
    const ArmCheck result = world.check();
    CHECK_FALSE(result.ok);
    CHECK(result.notChecked == Names{kHash});
    CHECK_MESSAGE(result.why.find("armed") != std::string::npos, result.why);
    CHECK(world.vehicle.lists == 0);
    CHECK(world.status().state == State::Outdated);         // and it is known that the list is wrong
    world.vehicle.armed = false;
    world.run(5s);
    CHECK(world.right());
}

TEST_CASE("before arming, PX4: one does not come when the list is read again. It is not ok, and nobody says that the vehicle has it no more")
{
    CheckWorld world(px4());
    world.entry("P0060").bits = bitsOf(9.f);
    world.loses("P0050");
    const ArmCheck result = world.check();
    CHECK_FALSE(result.ok);
    CHECK(result.notChecked == Names{kHash});
    CHECK_MESSAGE(result.why.find("did not come") != std::string::npos, result.why);
    REQUIRE(result.changed.size() == 1);
    CHECK(result.changed[0].name == "P0060");
}

TEST_CASE("before arming, PX4: the vehicle is lost while the list is read again")
{
    CheckWorld world(px4());
    world.entry("P0050").bits = bitsOf(8.f);
    world.begin();
    world.run(300ms);
    REQUIRE(world.results.empty());
    world.toApp = [](const auto &) { return 0; };
    world.beats = false;
    const ArmCheck result = world.ends();
    CHECK_FALSE(result.ok);
    CHECK_MESSAGE(result.why.find("lost") != std::string::npos, result.why);
}

TEST_CASE("before arming: the vehicle is lost during the check. It ends then, and is not ok when it is back")
{
    for (const auto &made : {copter(), px4()}) {
        CheckWorld world(made);
        world.toApp = [](const auto &) { return 0; };
        world.beats = false;
        const ArmCheck result = world.check();
        CHECK_FALSE(result.ok);
        CHECK_MESSAGE(result.why.find("lost") != std::string::npos, result.why);
        CHECK(world.took <= 4s);
        world.toApp = [](const auto &) { return 1; };
        world.beats = true;
        world.run(20s);
        CHECK(world.results.size() == 1);
    }
}

TEST_CASE("before arming: the parameters are not known, or not any more")
{
    ParamWorld never(copter());
    std::optional<ArmCheck> result;
    const auto take = [&](const ArmCheck &one) { result = one; };
    never.params.checkBeforeArm(1, take);
    never.run(500ms);
    REQUIRE(result);
    CHECK_FALSE(result->ok);
    CHECK_MESSAGE(result->why.find("have not been read") != std::string::npos, result->why);
    CHECK(never.vehicle.names.empty());

    result.reset();
    never.params.checkBeforeArm(9, take);
    never.run(500ms);
    REQUIRE(result);
    CHECK_FALSE(result->ok);
    CHECK_MESSAGE(result->why.find("no such vehicle") != std::string::npos, result->why);

    CheckWorld world(copter());
    world.params.load(1);
    world.begin();
    world.step();
    REQUIRE(world.results.size() == 1);
    CHECK_FALSE(world.results[0].ok);
    CHECK_MESSAGE(world.results[0].why.find("being read") != std::string::npos, world.results[0].why);
}

TEST_CASE("before arming: another autopilot. Nobody knows what is important there")
{
    ParamVehicle vehicle = copter();
    vehicle.autopilot = MAV_AUTOPILOT_GENERIC;
    ParamWorld world(vehicle);
    std::optional<ArmCheck> result;
    (void) world.load();                        // now it has said how it sends whole numbers
    REQUIRE(world.load().state == State::Complete);
    world.params.checkBeforeArm(1, [&](const ArmCheck &one) { result = one; });
    world.run(5s);
    REQUIRE(result);
    CHECK_FALSE(result->ok);
    CHECK_MESSAGE(result->why.find("this autopilot") != std::string::npos, result->why);
}

TEST_CASE("before arming: something is being written")
{
    for (const auto &made : {copter(), px4()}) {
        CheckWorld world(made);
        world.vehicle.insists["P0001"] = bitsOf(1.5f);      // so it takes long
        world.params.write(1, {{"P0001", 9.f}}, [](const auto &) {});
        world.begin();
        world.run(300ms);
        REQUIRE(world.results.size() == 1);
        CHECK_FALSE(world.results[0].ok);
        CHECK_FALSE(world.results[0].confirm);
        CHECK_MESSAGE(world.results[0].why.find("being written") != std::string::npos, world.results[0].why);
    }

    CheckWorld later(copter());                             // and when it begins during the check
    later.loses("FENCE_ACTION");
    later.begin();
    later.run(1s);
    REQUIRE(later.results.empty());
    later.params.write(1, {{"P0001", 9.f}}, [](const auto &) {});
    later.run(200ms);
    REQUIRE(later.results.size() == 1);
    CHECK_FALSE(later.results[0].ok);
}

TEST_CASE("before arming: the vehicle is still starting")
{
    CheckWorld world(copter());
    world.vehicle.state = MAV_STATE_BOOT;
    world.run(1500ms);
    world.forget();
    checkRefused(world, world.check(), "still starting");
}

TEST_CASE("before arming: another vehicle with this id comes during the check")
{
    CheckWorld world(copter());
    world.vehicle.answers = false;
    world.begin();
    world.run(1s);
    world.vehicle.uid2 = 99;
    world.wire->handler->received(Vehicle::bytes(world.vehicle.version()));
    world.run(300ms);
    REQUIRE(world.results.size() == 1);
    CHECK_FALSE(world.results[0].ok);
    CHECK_MESSAGE(world.results[0].why.find("another vehicle") != std::string::npos, world.results[0].why);
}

namespace {
/// Nobody hears the vehicle for a while. Then it is back, the same one, and its list has been read again
void lostAndBack(CheckWorld &world, const std::function<void()> &meanwhile = []() {})
{
    world.beats = false;
    world.toApp = world.toVehicle = [](const auto &) { return 0; };
    world.run(6s);
    REQUIRE(world.engine.vehicle(1)->lost);
    meanwhile();
    world.toApp = world.toVehicle = [](const auto &) { return 1; };
    world.beats = true;
    for (int i = 0; i < 600 && (i < 20 || world.status().state != State::Complete); ++i) {
        world.step();
    }
    REQUIRE(world.status().state == State::Complete);
}
Names namesOf(const ArmCheck &result)
{
    Names names;
    for (const auto &one : result.changed) {
        names.push_back(one.name);
    }
    return names;
}
} // namespace

TEST_CASE("before arming: another value since the vehicle was lost has to be confirmed, also when the list was read again since")
{
    for (const auto &[made, name] : {std::pair{copter(), "RTL_ALT_M"}, std::pair{px4(), "P0050"}}) {
        CAPTURE(name);
        CheckWorld world(made);
        const float before = world.has(name);
        lostAndBack(world, [&]() { world.entry(name).bits = bitsOf(before + 4.f); });
        REQUIRE(world.has(name) == before + 4.f);           // list() has it already
        const ArmCheck result = world.check();
        CHECK_MESSAGE(result.ok, result.why);
        CHECK(result.confirm);
        REQUIRE(namesOf(result) == Names{name});
        CHECK(number(result.changed[0].before) == before);
        CHECK(number(result.changed[0].now) == before + 4.f);
        const ArmCheck again = world.check();               // it has been said
        CHECK(again.ok);
        CHECK(again.changed.empty());
    }
}

TEST_CASE("before arming: the vehicle was lost, and nothing is another one. Nobody is asked")
{
    for (const auto &made : {copter(), px4()}) {
        CheckWorld world(made);
        lostAndBack(world);
        const ArmCheck result = world.check();
        CHECK_MESSAGE(result.ok, result.why);
        CHECK_FALSE(result.confirm);
        CHECK(result.changed.empty());
    }
}

TEST_CASE("before arming: the vehicle was lost twice. It is compared with what it had before the first time")
{
    for (const auto &[made, name] : {std::pair{copter(), "RTL_ALT_M"}, std::pair{px4(), "P0050"}}) {
        CAPTURE(name);
        CheckWorld world(made);
        const float before = world.has(name);
        lostAndBack(world, [&]() { world.entry(name).bits = bitsOf(before + 4.f); });
        SUBCASE("the second time nothing is another one") { lostAndBack(world); }
        SUBCASE("a check between them has not ended well")
        {
            world.beats = false;
            world.toApp = [](const auto &) { return 0; };
            CHECK_FALSE(world.check().ok);
            lostAndBack(world);
        }
        const ArmCheck result = world.check();
        CHECK_MESSAGE(result.ok, result.why);
        CHECK(result.confirm);
        REQUIRE(namesOf(result) == Names{name});
        CHECK(number(result.changed[0].before) == before);
    }
}

TEST_CASE("before arming: another value is heard after the vehicle is back and before its list is read again")
{
    CheckWorld world(copter());
    lostAndBack(world, [&]() {
        world.entry("RTL_ALT_M").bits = bitsOf(60.f);
        world.vehicle.answers = false;
        world.toApp = world.toVehicle = [](const auto &) { return 1; };
        world.beats = true;
        world.run(1s);
        world.says("RTL_ALT_M", 60.f);
        world.run(1s);
        world.vehicle.answers = true;
    });
    const ArmCheck result = world.check();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK(namesOf(result) == Names{"RTL_ALT_M"});
    CHECK(result.confirm);
}

TEST_CASE("before arming, ArduPilot: since the vehicle was lost an important one is there no more, or is new")
{
    Names without = kNames;
    std::erase(without, "FENCE_ACTION");
    {
        CheckWorld world(copter());
        lostAndBack(world, [&]() { std::erase_if(world.vehicle.table, [](const auto &one) { return one.name == "FENCE_ACTION"; }); });
        const ArmCheck result = world.check();
        CHECK_MESSAGE(result.ok, result.why);
        CHECK(result.confirm);
        REQUIRE(namesOf(result) == Names{"FENCE_ACTION"});
        CHECK(result.changed[0].before);
        CHECK_FALSE(result.changed[0].now);
        CHECK(result.absent == Names{"FENCE_ACTION"});
    }
    CheckWorld world(copter(without));
    lostAndBack(world, [&]() { world.vehicle.insert(60, {{"FENCE_ACTION", kFloat, bitsOf(3.f)}}); });
    const ArmCheck result = world.check();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK(result.confirm);
    REQUIRE(namesOf(result) == Names{"FENCE_ACTION"});
    CHECK_FALSE(result.changed[0].before);
    CHECK(result.changed[0].now);
    CHECK(result.absent.empty());
}

TEST_CASE("before arming, PX4: since the vehicle was lost only its count of the flights is another one. That need not be confirmed")
{
    auto vehicle = px4();
    vehicle.table.push_back({"COM_FLIGHT_UUID", kInt, 4});
    vehicle.notInHash.insert("COM_FLIGHT_UUID");
    CheckWorld world(vehicle);
    lostAndBack(world, [&]() {
        world.entry("COM_FLIGHT_UUID").bits = 5;
        world.vehicle.insert(20, {{"NEW_A", kFloat, bitsOf(1.f)}});     // the hash is another one: the list is read
    });
    const ArmCheck result = world.check();
    CHECK_MESSAGE(result.ok, result.why);
    CHECK_FALSE(result.confirm);
}

TEST_CASE("before arming: what was written here after the vehicle was back need not be confirmed")
{
    for (const auto &[made, name] : {std::pair{copter(), "RTL_ALT_M"}, std::pair{px4(), "P0050"}}) {
        CAPTURE(name);
        CheckWorld world(made);
        lostAndBack(world);
        std::optional<dh::Params::WriteResult> written;
        world.params.write(1, {{name, 60.f}}, [&](const auto &result) { written = result; });
        world.run(5s);
        REQUIRE(written);
        REQUIRE(world.has(name) == 60.f);
        world.vehicle.sets.clear();
        const ArmCheck result = world.check();
        CHECK_MESSAGE(result.ok, result.why);
        CHECK(result.changed.empty());
    }
}

TEST_CASE("before arming: another vehicle has come instead of the lost one. Its values are not compared with those of the other")
{
    for (const auto &[made, name] : {std::pair{copter(), "RTL_ALT_M"}, std::pair{px4(), "P0050"}}) {
        CAPTURE(name);
        CheckWorld world(made);
        lostAndBack(world, [&]() {
            world.vehicle.uid2 = 99;
            world.entry(name).bits = bitsOf(60.f);
        });
        const ArmCheck result = world.check();
        CHECK_MESSAGE(result.ok, result.why);
        CHECK(result.changed.empty());
    }
}

TEST_CASE("before arming: two checks at once, and one that is asked for in the answer of another")
{
    CheckWorld world(copter());
    world.entry("RTL_ALT_M").bits = bitsOf(60.f);
    int inside = 0;
    world.begin();
    world.params.checkBeforeArm(1, [&](const ArmCheck &) {
        world.params.checkBeforeArm(1, [&](const ArmCheck &one) { inside += one.ok; });
    });
    CHECK(world.ends().confirm);
    world.run(3s);
    CHECK(inside == 1);
}

namespace {
/// Its list is read again, and only a part of it has come when the link is cut. The one from before stays, with what has come:
/// the values are of two times
void cutWhileReadAgain(CheckWorld &world, const std::function<void()> &meanwhile)
{
    world.params.load(1);
    for (int i = 0; i < 50 && world.params.status(1).known < world.vehicle.table.size() / 3; ++i) {
        world.step();
    }
    REQUIRE(world.status().state == State::Loading);
    REQUIRE(world.status().known < world.vehicle.table.size());
    world.beats = false;
    world.toApp = world.toVehicle = [](const auto &) { return 0; };
    meanwhile();
    world.run(6s);
    REQUIRE(world.status().state == State::Incomplete);
}
} // namespace

TEST_CASE("before arming: the list was cut while it was read again. Its old values are not trusted (#194)")
{
    for (const bool isPx4 : {false, true}) {
        CAPTURE(isPx4);
        auto made = isPx4 ? px4() : copter();
        while (made.table.size() < 1000) {              // so that it takes some time to read them
            made.table.insert(made.table.begin(), {"A" + std::to_string(made.table.size()), kFloat, bitsOf(1.f)});
        }
        CheckWorld world(std::move(made));
        const std::string name = isPx4 ? "P0299" : "FENCE_ALT_MAX";        // among the last: it has not come again
        const float old = world.has(name);
        cutWhileReadAgain(world, [&]() { world.entry(name).bits = bitsOf(77.f); });     // and nobody has heard of it
        CHECK(world.params.list(1).size() == 1000);
        REQUIRE(world.has(name) == old);
        world.forget();
        checkRefused(world, world.check(), "lost");
        // The link is back: not before the whole list has been read, and then with the value of the vehicle
        world.beats = true;
        world.beat = 0;
        world.toApp = world.toVehicle = [](const auto &) { return 1; };
        int refused = 0;
        for (int i = 0; i < 600 && world.status().state != State::Complete; ++i) {
            world.step();
            if (world.status().state != State::Complete) {
                const size_t before = world.results.size();
                world.begin();
                world.step();
                if (world.results.size() > before) {
                    CHECK((!world.results.back().ok || world.has(name) == 77.f));
                    refused += !world.results.back().ok;
                }
            }
        }
        CHECK(refused > 0);
        REQUIRE(world.status().state == State::Complete);
        world.run(5s);
        CHECK(world.has(name) == 77.f);
        const ArmCheck result = world.check();
        CHECK(result.ok);
        CHECK(result.confirm);                  // it has changed while the vehicle was lost
        REQUIRE(namesOf(result) == Names{name});
        CHECK(number(result.changed[0].before) == old);
        CHECK(number(result.changed[0].now) == 77.f);
    }
}

TEST_CASE("before arming: one did not come when the list was read again. Its old value is there, and nothing is asked for (#194)")
{
    for (const bool isPx4 : {false, true}) {
        CAPTURE(isPx4);
        CheckWorld world(isPx4 ? px4() : copter());
        const std::string name = isPx4 ? "P0299" : "FENCE_ALT_MAX";
        const float old = world.has(name);
        world.entry(name).bits = bitsOf(77.f);                  // and nobody has heard of it
        world.loses(name);
        CHECK(world.load().state == State::Incomplete);
        CHECK(world.status().whole);
        REQUIRE(world.has(name) == old);
        world.run(1s);
        world.forget();
        checkRefused(world, world.check(), "did not come");
        world.toApp = [](const auto &) { return 1; };
        CHECK(world.load().state == State::Complete);
        CHECK(world.has(name) == 77.f);
        const ArmCheck result = world.check();
        CHECK(result.ok);
        CHECK_FALSE(result.confirm);
    }
}
