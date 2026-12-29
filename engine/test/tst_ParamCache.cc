#include <doctest.h>

#include "FakeParams.h"
#include "ParamCache.h"

using namespace fake;
using State = dh::Params::State;
using From = dh::Params::From;

namespace {
constexpr uint8_t kFloat = MAV_PARAM_TYPE_REAL32, kInt = MAV_PARAM_TYPE_INT32;

uint32_t bitsOf(float value) { return std::bit_cast<uint32_t>(value); }

/// 300 parameters, 5 of which its hash does not cover
ParamVehicle px4()
{
    ParamVehicle vehicle(MAV_AUTOPILOT_PX4, 295);
    vehicle.table[7] = {"P0007", kInt, uint32_t(-1062731519)};
    for (const char *name : {"CAL_ACC0_XOFF", "CAL_BARO0_OFF", "CAL_GYRO0_XOFF", "CAL_MAG0_XOFF", "LND_FLIGHT_T_LO"}) {
        vehicle.table.push_back({name, kFloat, bitsOf(0.25f)});
        vehicle.notInHash.insert(name);
    }
    vehicle.hashIsReal = true;
    return vehicle;
}

/// Each engine that is made with it has the files of the one before
struct Files
{
    std::map<std::string, std::string> all;
    int reads = 0, writes = 0;

    void giveTo(dh::Params &params)
    {
        params.useStore({[this](const std::string &key) -> std::optional<std::string> {
                             ++reads;
                             return all.contains(key) ? std::optional(all.at(key)) : std::nullopt;
                         },
                         [this](const std::string &key, const std::string &text) { ++writes; all[key] = text; }});
    }
};

struct CacheWorld : ParamWorld
{
    CacheWorld(ParamVehicle made, Files &files) : ParamWorld(std::move(made)) { files.giveTo(params); }

    dh::Params::Status loadFrom(From from)
    {
        params.load(1, from);
        return ends();
    }
    dh::Params::Status ends(std::chrono::seconds most = 60s)
    {
        for (auto passed = 0ms; passed < most && status().state != State::Complete; passed += 100ms) {
            step();
        }
        const auto result = status();
        run(1s);                                // what is kept is kept after it
        return result;
    }
    ParamVehicle::Entry &entry(const std::string &name)
    {
        return *std::find_if(vehicle.table.begin(), vehicle.table.end(), [&](const auto &one) { return one.name == name; });
    }
    void says(const std::string &name)
    {
        const auto at = size_t(&entry(name) - vehicle.table.data());
        wire->handler->received(Vehicle::bytes(vehicle.value(vehicle.table[at], uint16_t(at), uint16_t(vehicle.table.size()))));
    }
    std::set<std::string> namesAsked() const { return {vehicle.names.begin(), vehicle.names.end()}; }
};

/// The files after the first load of this vehicle
Files known(const ParamVehicle &vehicle = px4())
{
    Files files;
    CacheWorld world(vehicle, files);
    REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
    REQUIRE(files.all.size() == 1);
    files.reads = files.writes = 0;
    return files;
}

bool isHash(const mavlink_message_t &message)
{
    return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "_HASH_CHECK";
}

/// It is complete and right, and the whole list was read
void checkWhole(CacheWorld &world, const dh::Params::Status &status, int lists = 1)
{
    CHECK(status.state == State::Complete);
    CHECK_FALSE(status.fromCache);
    CHECK(world.right());
    CHECK(world.vehicle.lists == lists);
}
} // namespace

TEST_CASE("the hash of PX4: names and values in the order of the names, without those that it calls volatile")
{
    // Made with zlib of Python
    const dh::Params::List list{{"MC_ROLL_P", {kFloat, {6.5f, true}}}, {"COM_X", {kInt, {int64_t(-1), true}}},
                                {"BAT_LOW_THR", {kFloat, {0.15f, true}}}, {"CAL_BARO0_OFF", {kFloat, {3.f, true}}}};
    CHECK(dh::px4Hash(list) == 0x7e004931);
    CHECK(dh::px4Hash(list, {}) != 0x7e004931);
    CHECK(dh::px4Volatile().size() == 101);
    CHECK(dh::px4Volatile().contains("SENS_DPRES_OFF"));
}

TEST_CASE("what is kept comes back as it was, and a damaged file does not")
{
    dh::ParamCache cache{"2:07ff", "17956095 0a0b", 0xfedcba98, {}};
    cache.list = {{"A", {kInt, {int64_t(-1234567891), true}}}, {"B", {kFloat, {0.1f, true}}}, {"C", {kFloat, {-0.f, true}}},
                  {"D", {kFloat, {std::bit_cast<float>(0x7fc00001u), true}}}, {"ABCDEFGHIJKLMNOP", {kInt, {int64_t(2147483647), true}}}};
    const std::string text = dh::paramCacheText(cache);
    const auto back = dh::paramCacheFrom(text);
    REQUIRE(back);
    CHECK(back->vehicle == cache.vehicle);
    CHECK(back->firmware == cache.firmware);
    CHECK(back->hash == cache.hash);
    CHECK(back->list.size() == cache.list.size());
    CHECK(dh::px4Hash(back->list, {}) == dh::px4Hash(cache.list, {}));
    CHECK(std::get<int64_t>(back->list.at("A").value.value) == -1234567891);
    CHECK(back->list.at("B").type == kFloat);

    for (size_t i = 0; i < text.size(); ++i) {
        CAPTURE(i);
        std::string damaged = text;
        damaged[i] = char(damaged[i] ^ 1);
        CHECK_FALSE(dh::paramCacheFrom(damaged));
        CHECK_FALSE(dh::paramCacheFrom(text.substr(0, i)));
    }
    CHECK_FALSE(dh::paramCacheFrom(text + "x"));
    CHECK_FALSE(dh::paramCacheFrom(text + text));
}

TEST_CASE("the second time only those are read that the hash does not cover")
{
    Files files;
    {
        CacheWorld world(px4(), files);
        checkWhole(world, world.loadFrom(From::Cache));         // there is nothing yet
        CHECK(files.writes == 1);
    }
    CacheWorld world(px4(), files);
    world.entry("CAL_BARO0_OFF").bits = bitsOf(-11.f);          // the hash is the same
    const auto status = world.loadFrom(From::Cache);
    CHECK(status.state == State::Complete);
    CHECK(status.fromCache);
    CHECK(status.known == 300);
    CHECK(status.count == 300);
    CHECK(status.missing.empty());
    CHECK(status.hash == world.vehicle.realHash());
    CHECK(status.lists == 0);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 0);
    CHECK(world.vehicle.reads.empty());
    auto asked = world.vehicle.notInHash;
    asked.insert("_HASH_CHECK");
    CHECK(world.namesAsked() == asked);
    CHECK(world.vehicle.names.size() == 7);                     // the hash before and after
    CHECK(files.writes == 1);
}

TEST_CASE("a list from the store is one like any other: it can be written, and changes are said")
{
    Files files = known();
    CacheWorld world(px4(), files);
    REQUIRE(world.loadFrom(From::Cache).fromCache);
    dh::Params::WriteResult result;
    world.params.write(1, {{"P0010", 9.f}}, [&](const auto &all) { result = all; });
    world.run(2s);
    REQUIRE(result.size() == 1);
    CHECK(result[0].how == dh::Params::Written::How::Written);
    CHECK(world.right());
    int changes = 0;
    world.params.onChanged([&](const auto &) { ++changes; });
    world.run(5s);
    world.entry("P0020").bits = bitsOf(77.f);
    world.says("P0020");
    world.run(1s);
    CHECK(changes == 1);
    CHECK(world.right());
}

TEST_CASE("a value has changed since: the hash says so, the whole list is read and kept in place of the old one")
{
    Files files = known();
    const auto before = files.all;
    ParamVehicle vehicle = px4();
    vehicle.table[100].bits = bitsOf(77.f);
    {
        CacheWorld world(vehicle, files);
        checkWhole(world, world.loadFrom(From::Cache));
        CHECK(files.all.size() == 1);
        CHECK(files.all != before);
    }
    CacheWorld world(vehicle, files);
    CHECK(world.loadFrom(From::Cache).fromCache);
    CHECK(world.right());
}

TEST_CASE("the hash is the same, but not the parameters that it does not cover: the whole list")
{
    enum class Case { OneMore, OneLess, Another };
    for (const Case which : {Case::OneMore, Case::OneLess, Case::Another}) {
        CAPTURE(int(which));
        Files files = known();
        ParamVehicle vehicle = px4();
        if (which != Case::OneMore) {                           // PX4 still answers for it, but it is in no list any more
            vehicle.unused.push_back(vehicle.table.back());
            vehicle.table.pop_back();
        }
        if (which != Case::OneLess) {
            vehicle.table.push_back({"CAL_MAG1_XOFF", kFloat, bitsOf(4.f)});
            vehicle.notInHash.insert("CAL_MAG1_XOFF");
        }
        CacheWorld world(vehicle, files);
        checkWhole(world, world.loadFrom(From::Cache));
        if (which != Case::Another) {                           // the first answer has said it: nothing is asked for in vain
            CHECK(world.namesAsked() == std::set<std::string>{"_HASH_CHECK"});
        }
    }
}

TEST_CASE("another one appears while those are read that the hash does not cover: the whole list")
{
    for (const bool said : {false, true}) {
        CAPTURE(said);
        Files files = known();
        CacheWorld world(px4(), files);
        bool appeared = false;
        world.meanwhile = [&]() {
            if (!appeared && world.vehicle.names.size() > 1) {
                appeared = true;
                world.vehicle.table.push_back({"CAL_MAG1_XOFF", kFloat, bitsOf(4.f)});
                world.vehicle.notInHash.insert("CAL_MAG1_XOFF");
                if (said) {
                    world.says("CAL_MAG1_XOFF");
                }
            }
        };
        const auto status = world.loadFrom(From::Cache);
        REQUIRE(appeared);
        CHECK(status.state == State::Complete);
        CHECK(world.right());
        CHECK(world.vehicle.reads.empty());                     // not one by one
    }
}

TEST_CASE("the vehicle says its number only after the list has come: it is kept then")
{
    Files files;
    CacheWorld world(px4(), files);
    int answers = 0;
    world.toApp = [&](const auto &message) { return message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION && ++answers < 3 ? 0 : 1; };
    CHECK(world.loadFrom(From::Vehicle).state == State::Complete);
    CHECK(files.writes == 0);
    world.run(5s);
    CHECK(files.writes == 1);
}

TEST_CASE("one that the hash does not cover is not there any more, and PX4 says so: the whole list, at once")
{
    Files files = known();
    ParamVehicle vehicle = px4();
    vehicle.table.back() = {"CAL_MAG1_XOFF", kFloat, bitsOf(4.f)};
    vehicle.notInHash.insert("CAL_MAG1_XOFF");
    CacheWorld world(vehicle, files);
    checkWhole(world, world.loadFrom(From::Cache));
    CHECK(std::count(world.vehicle.names.begin(), world.vehicle.names.end(), "LND_FLIGHT_T_LO") == 1);
}

TEST_CASE("only who asks for it gets a list from the store")
{
    Files files = known();
    CacheWorld world(px4(), files);
    checkWhole(world, world.loadFrom(From::Vehicle));
    CHECK(files.reads == 0);
    CHECK(files.writes == 1);
    // After a loss it is the list that is there, and not the store, that is checked with the vehicle
    world.beats = false;
    world.toApp = [](const auto &) { return 0; };
    world.run(6s);
    world.beats = true;
    world.toApp = [](const auto &) { return 1; };
    world.run(20s);
    checkWhole(world, world.status(), 1);
    CHECK(files.reads == 0);
}

TEST_CASE("ArduPilot has no hash: nothing is kept and nothing is looked for")
{
    Files files;
    for (int i = 0; i < 2; ++i) {
        CacheWorld world(ParamVehicle(MAV_AUTOPILOT_ARDUPILOTMEGA, 300), files);
        checkWhole(world, world.loadFrom(From::Cache));
    }
    CHECK(files.reads == 0);
    CHECK(files.writes == 0);
}

TEST_CASE("the file is damaged, of another vehicle or of another firmware: the whole list")
{
    enum class Case { Damaged, Empty, OtherVehicle, OtherFirmware, WrongValue };
    for (const Case which : {Case::Damaged, Case::Empty, Case::OtherVehicle, Case::OtherFirmware, Case::WrongValue}) {
        CAPTURE(int(which));
        ParamVehicle other = px4();
        other.uid2 = which == Case::OtherVehicle ? 9 : 7;
        other.firmware += which == Case::OtherFirmware;
        Files files = known(px4());
        const std::string key = files.all.begin()->first;
        std::string text = known(other).all.begin()->second;
        if (which == Case::Damaged) {
            text[text.size() / 2] ^= 1;
        } else if (which == Case::Empty) {
            text.clear();
        } else if (which == Case::WrongValue) {                 // whole, but it is not what the hash was made of
            auto cache = dh::paramCacheFrom(text);
            REQUIRE(cache);
            cache->list.at("P0100").value.value = 77.f;
            text = dh::paramCacheText(*cache);
        }
        files.all = {{key, text}};
        CacheWorld world(px4(), files);
        checkWhole(world, world.loadFrom(From::Cache));
        CHECK(files.reads == 1);
        CacheWorld next(px4(), files);                          // it has been replaced
        CHECK(next.loadFrom(From::Cache).fromCache);
    }
}

TEST_CASE("each vehicle has a file of its own, whose name holds only letters, digits and -")
{
    Files files;
    for (const uint8_t uid : {7, 9}) {
        ParamVehicle vehicle = px4();
        vehicle.uid2 = uid;
        CacheWorld(vehicle, files).loadFrom(From::Vehicle);
    }
    CHECK(files.all.size() == 2);
    for (const auto &[key, text] : files.all) {
        CHECK(key.size() > 4);
        CHECK(std::all_of(key.begin(), key.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-'; }));
    }
}

TEST_CASE("a vehicle without a number, or one that does not say it: nothing is kept, and the whole list is read")
{
    for (const bool answers : {true, false}) {
        CAPTURE(answers);
        Files files;
        for (int i = 0; i < 2; ++i) {
            ParamVehicle vehicle = px4();
            vehicle.uid2 = 0;
            CacheWorld world(vehicle, files);
            world.toApp = [&](const auto &message) { return message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION && !answers ? 0 : 1; };
            checkWhole(world, world.loadFrom(From::Cache));
        }
        CHECK(files.writes == 0);
    }
}

TEST_CASE("the vehicle calls another one volatile that nobody here knows of: nothing is kept")
{
    Files files;
    ParamVehicle vehicle = px4();
    vehicle.notInHash.insert("P0050");
    CacheWorld world(vehicle, files);
    checkWhole(world, world.loadFrom(From::Cache));
    CHECK(files.writes == 0);
    vehicle.notInHash = {"CAL_ACC0_XOFF"};                      // or it covers one that is volatile here
    CacheWorld next(vehicle, files);
    checkWhole(next, next.loadFrom(From::Cache));
    CHECK(files.writes == 0);
}

TEST_CASE("a value changes while those are read that the hash does not cover: the one from the store is never called right")
{
    enum class Case { InHashSaid, InHashUnsaid, VolatileSaid };
    for (const Case which : {Case::InHashSaid, Case::InHashUnsaid, Case::VolatileSaid}) {
        CAPTURE(int(which));
        Files files = known();
        CacheWorld world(px4(), files);
        const std::string name = which == Case::VolatileSaid ? "CAL_ACC0_XOFF" : "P0100";
        bool changed = false;
        world.toApp = [&](const auto &message) {                // its answer is on the way already
            if (message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "CAL_ACC0_XOFF" && !changed) {
                changed = true;
                world.entry(name).bits = bitsOf(77.f);
            }
            return 1;
        };
        bool said = which == Case::InHashUnsaid;
        world.meanwhile = [&]() {
            if (changed && !said) {
                said = true;
                world.says(name);
            }
        };
        const auto status = world.loadFrom(From::Cache);
        REQUIRE(changed);
        CHECK(status.state == State::Complete);
        CHECK(world.right());
        CHECK(status.fromCache == (which == Case::VolatileSaid));
    }
}

TEST_CASE("answers get lost: they are asked for again, and never more at once than there is room for")
{
    ParamVehicle vehicle = px4();
    int n = 0;
    for (const std::string &name : dh::px4Volatile()) {
        if (vehicle.notInHash.insert(name).second) {
            vehicle.table.push_back({name, kFloat, bitsOf(float(++n))});
        }
    }
    Files files = known(vehicle);
    CacheWorld world(vehicle, files);
    std::set<std::string> lost;
    world.toApp = [&](const auto &message) {
        return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && lost.insert(idOf(message)).second ? 0 : 1;
    };
    const auto status = world.loadFrom(From::Cache);
    CHECK(status.fromCache);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 0);
    CHECK(world.mostAtOnce <= 10);
    CHECK(world.vehicle.names.size() == 2 * 101 + 3);
}

TEST_CASE("one of them never comes, or the hash does not: the whole list")
{
    enum class Case { Volatile, FirstHash, LastHash };
    for (const Case which : {Case::Volatile, Case::FirstHash, Case::LastHash}) {
        CAPTURE(int(which));
        Files files = known();
        CacheWorld world(px4(), files);
        int hashes = 0;
        world.toApp = [&](const auto &message) {
            if (world.vehicle.lists > 0) {
                return 1;
            }
            if (isHash(message)) {
                ++hashes;
                return which == Case::FirstHash || (which == Case::LastHash && hashes > 1) ? 0 : 1;
            }
            return which == Case::Volatile && message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "CAL_BARO0_OFF" ? 0 : 1;
        };
        checkWhole(world, world.loadFrom(From::Cache));
        CHECK(world.vehicle.names.size() <= 5 + 5 + 7);
    }
}

TEST_CASE("the link is cut meanwhile: what is not known yet is not shown, and it begins again when the vehicle is back")
{
    for (const auto after : {0ms, 100ms, 200ms, 300ms, 400ms, 500ms, 600ms}) {
        CAPTURE(after.count());
        Files files = known();
        CacheWorld world(px4(), files);
        world.toApp = [&](const auto &message) {                // stays in the middle until the link is cut
            return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "CAL_BARO0_OFF" ? 0 : 1;
        };
        world.params.load(1, From::Cache);
        world.run(after);
        world.beats = false;
        world.toApp = world.toVehicle = [](const auto &) { return 0; };
        world.entry("CAL_BARO0_OFF").bits = world.entry("CAL_ACC0_XOFF").bits = bitsOf(-11.f);
        world.run(6s);
        CHECK(world.status().state == State::Incomplete);
        CHECK(world.params.list(1).empty());
        world.beats = true;
        world.toApp = world.toVehicle = [](const auto &) { return 1; };
        const auto status = world.ends();
        CHECK(status.fromCache);
        CHECK(world.right());
        CHECK(world.vehicle.lists == 0);
    }
}

TEST_CASE("the firmware in the file is the one that was said when nobody doubted which vehicle it is")
{
    Files files;
    CacheWorld world(px4(), files);
    world.params.load(1, From::Vehicle);
    for (int i = 0; i < 50 && world.status().known < 50; ++i) {
        world.step();
    }
    REQUIRE(world.status().state == State::Loading);
    REQUIRE(world.status().known >= 50);
    world.beats = false;
    world.toApp = world.toVehicle = [](const auto &) { return 0; };
    world.run(6s);
    REQUIRE(world.status().state == State::Incomplete);
    // It comes back with the same number: this answer ends the doubt, but says another firmware. So the vehicle is asked again, for a new list
    world.entry("P0100").bits = bitsOf(77.f);
    world.vehicle.firmware += 1;
    world.beats = true;
    world.toApp = world.toVehicle = [](const auto &) { return 1; };
    CHECK(world.ends().state == State::Complete);
    CHECK(world.right());
    REQUIRE(files.all.size() == 1);
    const auto kept = dh::paramCacheFrom(files.all.begin()->second);
    REQUIRE(kept);
    ParamVehicle now = px4();
    now.firmware = world.vehicle.firmware;
    CHECK(kept->firmware == dh::paramCacheFrom(known(now).all.begin()->second)->firmware);
}

TEST_CASE("the link is cut while the list is read, and the same vehicle is back with another firmware: the list begins again")
{
    for (const uint8_t autopilot : {uint8_t(MAV_AUTOPILOT_PX4), uint8_t(MAV_AUTOPILOT_ARDUPILOTMEGA)}) {
        for (const bool other : {true, false}) {
            CAPTURE(int(autopilot));
            CAPTURE(other);
            ParamWorld world(ParamVehicle(autopilot, 1000));
            world.params.load(1);
            for (int i = 0; i < 50 && world.status().known < 300; ++i) {
                world.step();
            }
            REQUIRE(world.status().state == State::Loading);
            REQUIRE(world.status().known >= 300);
            world.beats = false;
            world.toApp = world.toVehicle = [](const auto &) { return 0; };
            world.run(6s);
            REQUIRE(world.status().state == State::Incomplete);
            // Nothing else tells: not its time, not the hash and not how many there are
            world.vehicle.firmware += other;
            world.vehicle.lists = 0;
            world.beats = true;
            world.toApp = world.toVehicle = [](const auto &) { return 1; };
            // The first end that it comes to. One that has gone on in the middle is Outdated then, and is read once more
            for (int i = 0; i < 600 && (world.status().state == State::Incomplete || world.status().state == State::Loading); ++i) {
                world.step();
            }
            CHECK(world.status().state == (other ? State::Complete : State::Outdated));
            CHECK(world.vehicle.lists == (other ? 1 : 0));
            CHECK(world.vehicle.reads.empty() == other);
            CHECK(world.right());
            world.run(30s);
            CHECK(world.status().state == State::Complete);
            CHECK(world.vehicle.lists == 1);
        }
    }
}

TEST_CASE("another build of the same version, which only its git hash tells, is another firmware")
{
    for (const size_t byte : {size_t(0), size_t(7)}) {
        CAPTURE(byte);
        for (const uint8_t autopilot : {uint8_t(MAV_AUTOPILOT_PX4), uint8_t(MAV_AUTOPILOT_ARDUPILOTMEGA)}) {
            CAPTURE(int(autopilot));                    // the link is cut while the list is read
            ParamWorld world(ParamVehicle(autopilot, 1000));
            world.vehicle.gitHash = {1, 2, 3, 4, 5, 6, 7, 8};
            const uint32_t version = world.vehicle.firmware;
            world.params.load(1);
            for (int i = 0; i < 50 && world.status().known < 300; ++i) {
                world.step();
            }
            REQUIRE(world.status().state == State::Loading);
            REQUIRE(world.status().known >= 300);
            world.beats = false;
            world.toApp = world.toVehicle = [](const auto &) { return 0; };
            world.run(6s);
            REQUIRE(world.status().state == State::Incomplete);
            world.vehicle.gitHash[byte] ^= 0x10;
            world.vehicle.lists = 0;
            world.beats = true;
            world.toApp = world.toVehicle = [](const auto &) { return 1; };
            for (int i = 0; i < 600 && (world.status().state == State::Incomplete || world.status().state == State::Loading); ++i) {
                world.step();
            }
            CHECK(world.vehicle.firmware == version);
            CHECK(world.status().state == State::Complete);     // Outdated: it has gone on in the middle
            CHECK(world.vehicle.lists == 1);
            CHECK(world.vehicle.reads.empty());
            CHECK(world.right());
        }

        ParamVehicle vehicle = px4();                   // and its list is in the store
        vehicle.gitHash = {1, 2, 3, 4, 5, 6, 7, 8};
        Files files = known(vehicle);
        CacheWorld same(vehicle, files);
        CHECK(same.loadFrom(From::Cache).fromCache);
        vehicle.gitHash[byte] ^= 0x10;
        CacheWorld other(vehicle, files);
        checkWhole(other, other.loadFrom(From::Cache));
    }
}

TEST_CASE("another firmware has come, and the link is cut once more: the list of this one goes on in the middle")
{
    ParamWorld world(ParamVehicle(MAV_AUTOPILOT_PX4, 1000));
    const auto cut = [&](uint32_t more) {
        for (int i = 0; i < 100 && !(world.status().state == State::Loading && world.status().known >= 300 && world.status().known < 900); ++i) {
            world.step();
        }
        REQUIRE(world.status().state == State::Loading);
        REQUIRE(world.status().known >= 300);
        world.beats = false;
        world.toApp = world.toVehicle = [](const auto &) { return 0; };
        world.run(6s);
        REQUIRE(world.status().state == State::Incomplete);
        world.vehicle.firmware += more;
        world.vehicle.lists = 0;
        world.beats = true;
        world.toApp = world.toVehicle = [](const auto &) { return 1; };
    };
    world.params.load(1);
    cut(1);
    for (int i = 0; i < 100 && world.vehicle.lists == 0; ++i) {
        world.step();
    }
    REQUIRE(world.vehicle.lists == 1);
    cut(0);
    for (int i = 0; i < 600 && world.status().state != State::Outdated; ++i) {
        world.step();
    }
    CHECK(world.status().state == State::Outdated);         // it has gone on, and is read once more
    CHECK(world.vehicle.lists == 0);
    CHECK_FALSE(world.vehicle.reads.empty());
    world.run(30s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.right());
}

TEST_CASE("the link is cut again and again: the store is not tried for ever")
{
    Files files = known();
    CacheWorld world(px4(), files);
    world.params.load(1, From::Cache);
    const auto never = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) == "CAL_BARO0_OFF" ? 0 : 1; };
    for (int i = 0; i < 10 && world.vehicle.lists == 0; ++i) {
        world.toApp = never;
        world.toVehicle = [](const auto &) { return 1; };
        world.beats = true;
        world.run(2s);
        world.beats = false;
        world.toApp = world.toVehicle = [](const auto &) { return 0; };
        world.run(6s);
    }
    CHECK(world.vehicle.lists == 1);
    CHECK(files.reads == 3);
}

TEST_CASE("two vehicles with the id: what is in the store is not taken before there is one again")
{
    Files files = known();
    World world;
    dh::Params params(world.engine, [&]() { return world.now; });
    files.giveTo(params);
    const auto wire = world.link().first;
    wire->many = true;
    ParamVehicle one = px4(), two = px4();
    int beat = 0;
    const auto run = [&](std::chrono::milliseconds time, bool secondSpeaks) {
        for (auto passed = 0ms; passed < time; passed += 100ms) {
            world.now += 100ms;
            const bool full = beat++ % 10 == 0;
            for (auto [vehicle, peer] : {std::pair(&one, 1u), std::pair(&two, 2u)}) {
                for (const auto &message : wire->takeSent(peer)) {
                    vehicle->handle(message);
                }
                if (peer == 2 && !secondSpeaks) {
                    continue;
                }
                if (full) {
                    wire->handler->received(vehicle->heartbeat(), peer);
                }
                for (const auto &message : vehicle->step()) {
                    wire->handler->received(Vehicle::bytes(message), peer);
                }
            }
            world.engine.tick();
            params.tick();
        }
    };
    run(3s, true);
    REQUIRE(world.engine.vehicle(1)->twoAddresses);
    params.load(1, From::Cache);
    run(5s, true);
    CHECK(params.status(1).state == State::Loading);
    CHECK(files.reads == 0);
    run(10s, false);
    REQUIRE_FALSE(world.engine.vehicle(1)->twoAddresses);
    CHECK(params.status(1).state == State::Complete);
    CHECK(params.status(1).fromCache);
    CHECK(one.lists == 0);
}

TEST_CASE("the vehicle has just been switched on: the store is asked when it has started")
{
    Files files = known();
    CacheWorld world(px4(), files);
    world.vehicle.state = MAV_STATE_BOOT;
    world.wire->handler->received(world.vehicle.heartbeat());
    world.params.load(1, From::Cache);
    world.run(3s);
    CHECK(files.reads == 0);
    world.vehicle.state = MAV_STATE_STANDBY;
    CHECK(world.ends().fromCache);
    CHECK(world.right());
}

TEST_CASE("one is read by its name while the store is used: it gets its answer")
{
    Files files = known();
    CacheWorld world(px4(), files);
    std::optional<dh::Params::ReadResult> result;
    world.params.load(1, From::Cache);
    world.params.read(1, "CAL_ACC0_XOFF", [&](const auto &one) { result = one; });
    CHECK(world.ends().fromCache);
    REQUIRE(result);
    CHECK(result->param);
    CHECK(world.right());
}

TEST_CASE("there is a list already, and the link is cut while the store is used: the status is the one of that list")
{
    Files files = known();
    const auto old = files.all;
    auto vehicle = px4();
    for (auto &one : vehicle.table) {
        if (vehicle.notInHash.contains(one.name)) {
            one.bits = bitsOf(1.f);                             // the store will have 0.25, and the hash is the same
        }
    }
    CacheWorld world(vehicle, files);
    REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
    files.all = old;
    const auto before = world.status();
    const auto list = [&]() {
        const auto has = world.params.list(1);
        return has.size() == 300 && std::all_of(vehicle.notInHash.begin(), vehicle.notInHash.end(), [&](const auto &name) {
            return has.at(name).value.value == dh::Params::List::mapped_type{kFloat, {1.f, true}}.value.value;
        });
    };
    world.meanwhile = [&]() { CHECK(list()); };
    world.vehicle.names.clear();
    world.toApp = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && !isHash(message) ? 0 : 1; };
    world.params.load(1, From::Cache);
    world.run(1s);
    REQUIRE(world.status().state == State::Loading);
    REQUIRE(world.namesAsked().contains("CAL_ACC0_XOFF"));      // the hash was the same
    world.beats = false;
    world.run(6s);
    const auto status = world.status();
    CHECK(status.state == State::Incomplete);
    CHECK(status.why.find("lost") != std::string::npos);
    CHECK(status.known == world.params.list(1).size());
    CHECK(status.count == before.count);
    CHECK(status.hash == before.hash);
    CHECK(status.missing.empty());
    CHECK_FALSE(status.fromCache);
    world.toApp = [](const auto &) { return 1; };
    world.beats = true;
    world.beat = 0;
    world.vehicle.state = MAV_STATE_BOOT;                       // it waits until the vehicle has started
    world.run(2s);
    CHECK(world.status().state == State::Loading);
    CHECK(world.status().known == 0);                           // not how many the store has
    world.vehicle.state = MAV_STATE_STANDBY;
    world.beat = 0;
    const auto after = world.ends();
    CHECK(after.state == State::Complete);
    CHECK(after.fromCache);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 1);                            // only the one of From::Vehicle
}

TEST_CASE("another vehicle comes while the store is used, or before: its whole list is read, though it has a file too")
{
    enum class When { Stored, WriteSent, WriteWaits };
    for (const When when : {When::Stored, When::WriteSent, When::WriteWaits}) {
        for (const bool armed : {false, true}) {
            CAPTURE(int(when));
            CAPTURE(armed);
            auto next = px4();
            next.uid2 = 8;
            Files files = known(next);
            CacheWorld world(px4(), files);
            REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
            REQUIRE(files.all.size() == 2);
            std::vector<dh::Params::WriteResult> results;
            const auto write = [&](const char *name) {
                world.params.write(1, {{name, 9.f}}, [&](const auto &result) { results.push_back(result); });
            };
            int sets = 0;
            world.toVehicle = [&](const auto &message) {
                sets += message.msgid == MAVLINK_MSG_ID_PARAM_SET;
                return message.msgid == MAVLINK_MSG_ID_PARAM_SET ? 0 : 1;
            };
            world.toApp = [](const auto &message) { return isHash(message) ? 0 : 1; };
            if (when == When::WriteSent) {
                write("P0001");
                world.run(300ms);
                REQUIRE(sets == 1);
            } else if (when == When::WriteWaits) {
                world.wire->takes = false;
                write("P0001");
                world.run(300ms);
            }
            world.params.load(1, From::Cache);
            world.run(500ms);
            if (when == When::Stored) {
                write("P0001");
                world.run(100ms);
            }
            REQUIRE(world.status().state == State::Loading);
            REQUIRE(files.reads == int(when == When::Stored));
            REQUIRE(results.size() == size_t(when == When::Stored));
            const int before = sets, lists = world.vehicle.lists;
            world.wire->takes = true;
            world.toApp = [](const auto &) { return 1; };
            world.vehicle.uid2 = 8;
            world.vehicle.armed = armed;
            world.wire->handler->received(world.vehicle.heartbeat());
            world.wire->handler->received(Vehicle::bytes(world.vehicle.version()));
            world.run(20s);
            REQUIRE(results.size() == 1);
            CHECK(results[0][0].how == (when == When::WriteSent ? dh::Params::Written::How::Unknown : dh::Params::Written::How::NotSent));
            CHECK(sets == before);
            if (armed) {
                CHECK(world.status().state == State::Outdated);
                CHECK(world.vehicle.lists == lists);
                CHECK(world.params.list(1).empty());
                world.vehicle.armed = false;
                world.run(20s);
            }
            checkWhole(world, world.status(), lists + 1);
            CHECK(files.reads == int(when == When::Stored));    // never the one of the new vehicle
        }
    }
}

namespace {
/// Its list is complete, then the link is gone for 6 s and `meanwhile` happens. It is back, and nothing was asked for before that
void lose(ParamWorld &world, const std::function<void()> &meanwhile = {})
{
    world.beats = false;
    world.toApp = world.toVehicle = [](const auto &) { return 0; };
    world.run(6s);
    if (meanwhile) {
        meanwhile();
    }
    world.vehicle.names.clear();
    world.vehicle.lists = 0;
    world.beats = true;
    world.beat = 0;
    world.toApp = world.toVehicle = [](const auto &) { return 1; };
}

/// It ends complete and right, was never called complete with a wrong value, and the whole list was asked for so many times
void checkAfterLoss(CacheWorld &world, int lists)
{
    world.step();                               // until then it is the state from before the loss
    bool wrong = false;
    world.meanwhile = [&]() { wrong = wrong || (world.status().state == State::Complete && !world.right()); };
    world.run(40s);
    world.meanwhile = {};
    CHECK_FALSE(wrong);
    checkWhole(world, world.status(), lists);
}
} // namespace

TEST_CASE("the same PX4 is back after a loss, with the same hash: only those are read that it does not cover (#182)")
{
    for (const bool store : {false, true}) {
        for (const std::string changed : {"", "CAL_BARO0_OFF"}) {
            CAPTURE(store);
            CAPTURE(changed);
            Files files;
            CacheWorld world(px4(), files);
            if (!store) {
                world.params.useStore({});
            }
            REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
            lose(world, [&]() {
                if (!changed.empty()) {
                    world.entry(changed).bits = bitsOf(-10.99f);
                }
            });
            checkAfterLoss(world, 0);
            auto expected = world.vehicle.notInHash;
            expected.insert("_HASH_CHECK");
            CHECK(world.namesAsked() == expected);
            CHECK(world.vehicle.reads.empty());
            CHECK(files.reads == 0);
            lose(world);                        // and once more
            checkAfterLoss(world, 0);
        }
    }
}

TEST_CASE("the same PX4 is back armed: nothing is read before it is disarmed, and then only those that the hash does not cover (#182)")
{
    Files files;
    CacheWorld world(px4(), files);
    REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
    lose(world, [&]() {
        world.vehicle.armed = true;
        world.entry("CAL_BARO0_OFF").bits = bitsOf(-10.99f);
    });
    world.run(20s);
    CHECK(world.status().state == State::Outdated);
    CHECK(world.vehicle.names.empty());
    CHECK(world.vehicle.lists == 0);
    world.vehicle.armed = false;
    world.beat = 0;
    checkAfterLoss(world, 0);
}

TEST_CASE("armed while those are read that the hash does not cover: they do not keep the place of what is asked for in flight (#182)")
{
    Files files;
    ParamVehicle vehicle = px4();
    for (const std::string &name : dh::px4Volatile()) {        // more than there is room for at once
        if (vehicle.notInHash.size() < 25 && vehicle.notInHash.insert(name).second) {
            vehicle.table.push_back({name, kFloat, bitsOf(0.25f)});
        }
    }
    CacheWorld world(vehicle, files);
    REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
    lose(world);
    world.toApp = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && !isHash(message) ? 0 : 1; };
    for (int i = 0; i < 100 && world.namesAsked().size() < 11; ++i) {
        world.step();
    }
    REQUIRE(world.namesAsked().size() == 11);                   // the hash, and as many as are asked for at once
    REQUIRE(world.status().state == State::Loading);
    world.vehicle.armed = true;
    world.beat = 0;
    world.step();
    REQUIRE(world.status().state == State::Outdated);
    world.toApp = [](const auto &) { return 1; };
    world.run(5s);
    world.vehicle.names.clear();
    dh::Params::ReadResult result;
    int answers = 0;
    world.params.read(1, "P0050", [&](const auto &one) {
        result = one;
        ++answers;
    });
    world.run(2s);
    CHECK(answers == 1);
    REQUIRE(result.param);
    CHECK(result.param->value.value == dh::ParamValue{50.5f, true}.value);
    CHECK(world.namesAsked() == std::set<std::string>{"P0050"});       // nothing else in flight
    CHECK(world.status().state == State::Outdated);
    CHECK(world.vehicle.lists == 0);
    world.vehicle.armed = false;
    world.beat = 0;
    checkAfterLoss(world, 0);
}

TEST_CASE("a second vehicle comes while those are read that the hash does not cover: they do not keep the place of read() (#182)")
{
    ParamVehicle one = px4();
    for (const std::string &name : dh::px4Volatile()) {        // more than there is room for at once
        if (one.notInHash.size() < 25 && one.notInHash.insert(name).second) {
            one.table.push_back({name, kFloat, bitsOf(0.25f)});
        }
    }
    ParamVehicle two = one;
    Files files = known(one);
    World world;
    dh::Params params(world.engine, [&]() { return world.now; });
    files.giveTo(params);
    const auto wire = world.link().first;
    wire->many = true;
    int beat = 0;
    bool secondSpeaks = false;
    const auto step = [&]() {
        world.now += 100ms;
        const bool full = beat++ % 10 == 0;
        for (auto [vehicle, peer] : {std::pair(&one, 1u), std::pair(&two, 2u)}) {
            for (const auto &message : wire->takeSent(peer)) {
                vehicle->handle(message);
            }
            if (peer == 2 && !secondSpeaks) {
                continue;
            }
            if (full) {
                wire->handler->received(vehicle->heartbeat(), peer);
            }
            for (const auto &message : vehicle->step()) {
                if (message.msgid != MAVLINK_MSG_ID_PARAM_VALUE || isHash(message)) {      // the others are lost
                    wire->handler->received(Vehicle::bytes(message), peer);
                }
            }
        }
        world.engine.tick();
        params.tick();
    };
    const auto asked = [&]() { return std::set<std::string>(one.names.begin(), one.names.end()).size(); };
    step();
    params.load(1, From::Cache);
    for (int i = 0; i < 100 && asked() < 11; ++i) {
        step();
    }
    REQUIRE(asked() == 11);                     // the hash, and as many as are asked for at once
    secondSpeaks = true;
    beat = 0;
    step();
    REQUIRE(world.engine.vehicle(1)->twoAddresses);
    REQUIRE(params.status(1).state == State::Loading);
    dh::Params::ReadResult result;
    int answers = 0;
    params.read(1, "P0050", [&](const auto &answer) {
        result = answer;
        ++answers;
    });
    for (int i = 0; i < 100; ++i) {             // 10 s: longer than all tries of one question
        step();
    }
    CHECK(params.status(1).state == State::Loading);           // it still waits until there is one
    CHECK(answers == 1);
    CHECK_FALSE(result.param);
    CHECK_MESSAGE(result.why.find("two addresses") != std::string::npos, result.why);
}

TEST_CASE("the same PX4 is back, and the link is cut while those are read that the hash does not cover: they are read again (#182)")
{
    Files files;
    CacheWorld world(px4(), files);
    REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
    lose(world);
    world.toApp = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && !isHash(message) ? 0 : 1; };
    world.run(2s);
    CHECK(world.namesAsked().contains("CAL_BARO0_OFF"));
    CHECK(world.status().state == State::Loading);
    CHECK(world.vehicle.lists == 0);
    lose(world, [&]() { world.entry("CAL_BARO0_OFF").bits = bitsOf(-10.99f); });
    checkAfterLoss(world, 0);
}

TEST_CASE("the same PX4 is back after a loss, and something speaks against its list: the whole one (#182)")
{
    enum class Case { Covered, Two, More, Version, GitHash, NoHash, NoValue, Started };
    for (const Case which : {Case::Covered, Case::Two, Case::More, Case::Version, Case::GitHash, Case::NoHash, Case::NoValue, Case::Started}) {
        CAPTURE(int(which));
        Files files;
        CacheWorld world(px4(), files);
        REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
        lose(world, [&]() {
            if (which == Case::Covered || which == Case::Two) {
                world.entry("P0050").bits = bitsOf(77.f);
            }
            if (which == Case::Two) {
                world.entry("CAL_BARO0_OFF").bits = bitsOf(-10.99f);
            }
            if (which == Case::More) {              // the hash does not cover it: only the number tells
                world.vehicle.table.push_back({"CAL_MAG1_XOFF", kFloat, bitsOf(1.f)});
                world.vehicle.notInHash.insert("CAL_MAG1_XOFF");
            }
            world.vehicle.firmware += which == Case::Version;
            world.vehicle.gitHash[7] ^= which == Case::GitHash;
            if (which == Case::Started) {
                world.vehicle.state = MAV_STATE_BOOT;
            }
        });
        if (which == Case::NoHash || which == Case::NoValue) {
            world.toApp = [&, which](const auto &message) {
                const bool lost = message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && world.vehicle.lists == 0
                    && isHash(message) == (which == Case::NoHash);
                return lost ? 0 : 1;
            };
        }
        if (which == Case::Started) {
            world.run(3s);
            world.vehicle.state = MAV_STATE_STANDBY;
            world.beat = 0;
        }
        checkAfterLoss(world, 1);
    }
}

TEST_CASE("another version of PX4 calls others volatile than are known here: after a loss always the whole list (#182)")
{
    enum class Case { OneMore, OneLess, Unknown };
    for (const Case which : {Case::OneMore, Case::OneLess, Case::Unknown}) {
        CAPTURE(int(which));
        ParamVehicle vehicle = px4();
        std::string name = "P0050";
        if (which == Case::OneMore) {
            vehicle.notInHash.insert(name);
        } else if (which == Case::OneLess) {
            vehicle.notInHash.erase(name = "CAL_BARO0_OFF");
        } else {                                    // a name that is known nowhere
            name = "CAL_NEW_OFF";
            vehicle.table.push_back({name, kFloat, bitsOf(0.25f)});
            vehicle.notInHash.insert(name);
        }
        for (const bool changes : {false, true}) {
            CAPTURE(changes);                       // OneMore, Unknown: the vehicle has the same hash as before all the same
            Files files;
            CacheWorld world(vehicle, files);
            REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
            const auto hash = world.vehicle.realHash();
            lose(world, [&]() {
                if (changes) {
                    world.entry(name).bits = bitsOf(77.f);
                }
            });
            CHECK((world.vehicle.realHash() == hash) == (!changes || which != Case::OneLess));
            checkAfterLoss(world, 1);
        }
    }
}

TEST_CASE("a parameter changes while those are read that the hash does not cover, after a loss: the old value is never called right (#182)")
{
    Files files;
    CacheWorld world(px4(), files);
    REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
    lose(world);
    bool changed = false;
    world.toApp = [&](const auto &message) {
        if (message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && !isHash(message) && !changed) {
            changed = true;
            world.entry("P0100").bits = bitsOf(77.f);       // and nobody says it
        }
        return 1;
    };
    checkAfterLoss(world, 1);
    CHECK(changed);
}

TEST_CASE("back armed with another firmware, which it says twice: the whole list when it is disarmed (#182)")
{
    Files files;
    CacheWorld world(px4(), files);
    REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
    lose(world, [&]() {
        world.vehicle.armed = true;
        ++world.vehicle.firmware;
    });
    world.run(5s);
    REQUIRE(world.status().state == State::Outdated);
    world.wire->handler->received(Vehicle::bytes(world.vehicle.version()));
    world.run(1s);
    world.vehicle.armed = false;
    world.beat = 0;
    checkAfterLoss(world, 1);
}

TEST_CASE("something is written, and then the vehicle is lost and back: the store has what it has now (#182)")
{
    Files files;
    CacheWorld world(px4(), files);
    REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
    world.params.write(1, {{"P0050", 77.f}}, [](const auto &) {});
    world.run(2s);
    lose(world);
    world.run(40s);
    REQUIRE(world.status().state == State::Complete);
    CHECK(world.right());
    CHECK(world.vehicle.lists == 0);            // it has the hash of the list with what was written
    CacheWorld next(world.vehicle, files);
    CHECK(next.loadFrom(From::Cache).fromCache);
    CHECK(next.right());
    CHECK(next.vehicle.lists == 0);
}

TEST_CASE("PX4 was lost, is back, and later it starts again without a loss: then the whole list (#182)")
{
    Files files;
    CacheWorld world(px4(), files);
    REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
    lose(world);
    world.run(20s);
    REQUIRE(world.status().state == State::Complete);
    world.vehicle.lists = 0;
    world.vehicle.state = MAV_STATE_BOOT;
    world.beat = 0;
    world.run(2s);
    world.vehicle.state = MAV_STATE_STANDBY;
    world.beat = 0;
    checkAfterLoss(world, 1);
}

TEST_CASE("the same ArduPilot is back after a loss: it has no hash, so the whole list (#182)")
{
    Files files;
    CacheWorld world(ParamVehicle(MAV_AUTOPILOT_ARDUPILOTMEGA, 300), files);
    REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
    lose(world);
    checkAfterLoss(world, 1);
}

namespace {
/// A vehicle, and later another one with the same id at another address. What `lost` says does not come from either
struct TwoWithOneId : World
{
    ParamVehicle one, two;
    dh::Params params{engine, [this]() { return now; }};
    std::shared_ptr<Wire> wire = link().first;
    bool firstSpeaks = true, secondSpeaks = false;
    std::function<bool(const mavlink_message_t &)> lost = [](const auto &) { return false; };
    int beat = 0;

    explicit TwoWithOneId(const ParamVehicle &made) : one(made), two(made) { wire->many = true; }
    void step()
    {
        now += 100ms;
        const bool full = beat++ % 10 == 0;
        for (auto [vehicle, peer, speaks] : {std::tuple(&one, 1u, firstSpeaks), std::tuple(&two, 2u, secondSpeaks)}) {
            for (const auto &message : wire->takeSent(peer)) {
                if (speaks) {
                    vehicle->handle(message);
                }
            }
            if (!speaks) {
                continue;
            }
            if (full) {
                wire->handler->received(vehicle->heartbeat(), peer);
            }
            for (const auto &message : vehicle->step()) {
                if (!lost(message)) {
                    wire->handler->received(Vehicle::bytes(message), peer);
                }
            }
        }
        engine.tick();
        params.tick();
    }
    void run(std::chrono::milliseconds time)
    {
        for (auto passed = 0ms; passed < time; passed += 100ms) {
            step();
        }
    }
};
} // namespace

TEST_CASE("a second vehicle comes while the missing ones are asked for: they do not keep the place of read() (#182)")
{
    for (const uint8_t autopilot : {uint8_t(MAV_AUTOPILOT_PX4), uint8_t(MAV_AUTOPILOT_ARDUPILOTMEGA)}) {
        CAPTURE(int(autopilot));
        TwoWithOneId world(ParamVehicle(autopilot, 300));
        world.lost = [](const auto &message) {          // more than are asked for at once
            return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) >= "P0100" && idOf(message) < "P0140";
        };
        world.step();
        world.params.load(1);
        for (int i = 0; i < 200 && world.one.reads.size() < 10; ++i) {
            world.step();
        }
        REQUIRE(world.one.reads.size() == 10);
        world.secondSpeaks = true;
        world.beat = 0;
        world.step();
        REQUIRE(world.engine.vehicle(1)->twoAddresses);
        REQUIRE(world.params.status(1).state == State::Loading);
        dh::Params::ReadResult result;
        int answers = 0;
        world.params.read(1, "P0050", [&](const auto &answer) {
            result = answer;
            ++answers;
        });
        world.run(10s);                                 // longer than all tries of one question
        CHECK(world.params.status(1).state == State::Loading);
        CHECK(answers == 1);
        CHECK_FALSE(result.param);
        CHECK_MESSAGE(result.why.find("two addresses") != std::string::npos, result.why);
    }
}

TEST_CASE("the list is cut, and two vehicles with the id come back: the status says nothing of the list that was cut (#182)")
{
    TwoWithOneId world(px4());
    world.step();
    world.lost = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && !isHash(message) && idOf(message) >= "P0100"; };
    world.params.load(1);
    world.run(1s);
    world.firstSpeaks = false;
    world.run(6s);
    auto status = world.params.status(1);
    REQUIRE(status.state == State::Incomplete);
    REQUIRE_FALSE(status.missing.empty());
    REQUIRE(status.hash);
    world.firstSpeaks = world.secondSpeaks = true;
    world.beat = 0;
    world.step();
    REQUIRE(world.engine.vehicle(1)->twoAddresses);
    status = world.params.status(1);
    CHECK(status.state == State::Loading);
    CHECK(status.known == 0);
    CHECK(status.count == 0);
    CHECK(status.missing.empty());
    CHECK_FALSE(status.hash);
}

TEST_CASE("two vehicles with the id do not go away while the list is read: when it ends the status has no hash (#182)")
{
    TwoWithOneId world(px4());
    world.step();
    world.lost = [](const auto &message) { return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && !isHash(message) && idOf(message) >= "P0100"; };
    world.params.load(1);
    world.run(1s);
    REQUIRE(world.params.status(1).known > 0);
    world.secondSpeaks = true;
    world.run(40s);
    const auto status = world.params.status(1);
    CHECK(status.state == State::Incomplete);
    CHECK_MESSAGE(status.why.find("two addresses") != std::string::npos, status.why);
    CHECK(status.known == 0);
    CHECK(status.count == 0);
    CHECK(status.missing.empty());
    CHECK_FALSE(status.hash);                           // nobody knows of which one it is
}

TEST_CASE("the vehicle is back, and says its number before the first tick() after its heartbeat: the list is still read again")
{
    for (const uint8_t autopilot : {uint8_t(MAV_AUTOPILOT_PX4), uint8_t(MAV_AUTOPILOT_ARDUPILOTMEGA)}) {
        for (const int firmware : {0, 1}) {
            for (const bool heartbeatFirst : {true, false}) {
                CAPTURE(int(autopilot));
                CAPTURE(firmware);
                CAPTURE(heartbeatFirst);
                Files files;
                CacheWorld world(autopilot == MAV_AUTOPILOT_PX4 ? px4() : ParamVehicle(autopilot, 300), files);
                REQUIRE(world.loadFrom(From::Vehicle).state == State::Complete);
                const auto toApp = world.toApp, toVehicle = world.toVehicle;
                world.beats = false;
                world.toApp = world.toVehicle = [](const auto &) { return 0; };
                world.run(6s);
                REQUIRE(world.engine.vehicle(1)->lost);
                world.vehicle.lists = 0;
                world.vehicle.firmware += uint32_t(firmware);
                world.entry("P0020").bits = bitsOf(77.f);           // and nobody has heard of it
                world.toApp = toApp;
                world.toVehicle = toVehicle;
                world.beats = true;
                world.beat = 1;                                     // not at once: the one below is the first
                const auto version = Vehicle::bytes(world.vehicle.version());
                if (!heartbeatFirst) {
                    world.wire->handler->received(version);
                }
                world.wire->handler->received(world.vehicle.heartbeat());
                if (heartbeatFirst) {
                    world.wire->handler->received(version);         // another station has asked for it, or it was on its way
                }
                world.engine.tick();
                world.params.tick();
                CHECK(world.status().state != State::Complete);
                world.run(1s);
                checkWhole(world, world.ends());
            }
        }
    }
}

namespace {
/// A list whose missing ones are being asked for, as many at once as there is room for
void untilTheMissingOnes(ParamWorld &world)
{
    world.toApp = [](const auto &message) {
        return message.msgid == MAVLINK_MSG_ID_PARAM_VALUE && idOf(message) >= "P0100" && idOf(message) < "P0140" ? 0 : 1;
    };
    world.params.load(1);
    for (int i = 0; i < 200 && world.vehicle.reads.size() < 10; ++i) {
        world.step();
    }
    REQUIRE(world.vehicle.reads.size() == 10);
}
/// How long read() takes, or nothing within 30 s
std::optional<std::chrono::milliseconds> timeOfRead(ParamWorld &world)
{
    int answers = 0;
    dh::Params::ReadResult result;
    world.params.read(1, "P0050", [&](const auto &answer) {
        result = answer;
        ++answers;
    });
    for (auto passed = 0ms; passed < 30s; passed += 100ms) {
        world.step();
        if (answers) {
            CHECK(answers == 1);
            CHECK_MESSAGE(result.param, result.why);
            return passed;
        }
    }
    return {};
}
} // namespace

TEST_CASE("the list ends while the missing ones are asked for: they do not keep the place of read()")
{
    for (const uint8_t autopilot : {uint8_t(MAV_AUTOPILOT_PX4), uint8_t(MAV_AUTOPILOT_ARDUPILOTMEGA)}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 300));
        untilTheMissingOnes(world);
        for (int i = 0; i < 10100; ++i) {                           // more names than a vehicle can have
            char name[17];
            std::snprintf(name, sizeof name, "X%05d", i);
            world.wire->handler->received(Vehicle::bytes(world.vehicle.value({name, kFloat, 0}, 65535, 300)));
        }
        world.step();
        REQUIRE(world.status().state == State::Incomplete);
        const auto time = timeOfRead(world);
        CHECK_MESSAGE(time.value_or(30s) <= 1s, time.value_or(30s).count(), " ms");
    }
}

TEST_CASE("the list begins again while the missing ones are asked for, and has to wait: they do not keep the place of read()")
{
    for (const uint8_t autopilot : {uint8_t(MAV_AUTOPILOT_PX4), uint8_t(MAV_AUTOPILOT_ARDUPILOTMEGA)}) {
        CAPTURE(int(autopilot));
        ParamWorld world(ParamVehicle(autopilot, 300));
        untilTheMissingOnes(world);
        world.vehicle.state = MAV_STATE_BOOT;
        world.wire->handler->received(world.vehicle.heartbeat());
        world.params.load(1);
        const auto time = timeOfRead(world);
        CHECK_MESSAGE(time.value_or(30s) <= 1s, time.value_or(30s).count(), " ms");
    }
}

namespace {
/// The hash that PX4 sends before the list is lost, `most` times. Its answers to questions come
void losesTheFirstHash(CacheWorld &world, int most = 1000)
{
    world.toApp = [&world, most, said = 0, lost = 0](const auto &message) mutable {
        if (!isHash(message)) {
            return 1;
        }
        const auto asked = std::count(world.vehicle.names.begin(), world.vehicle.names.end(), "_HASH_CHECK");
        if (++said - lost > asked && lost < most) {
            ++lost;
            return 0;
        }
        return 1;
    };
}

/// P0050 changes in these lists after it has come, and nobody hears of it
void changesUnseen(CacheWorld &world, std::set<int> lists)
{
    world.meanwhile = [&world, lists]() mutable {
        if (world.vehicle.reached() >= 200 && world.vehicle.reached() < 300 && lists.erase(world.vehicle.lists) > 0) {
            world.entry("P0050").bits = bitsOf(1000.f + float(world.vehicle.lists));
        }
    };
}
} // namespace

TEST_CASE("the first hash of PX4 is lost and a value changes unseen: the old one is never called right (#231)")
{
    for (const int most : {1, 1000}) {
        CAPTURE(most);
        Files files;
        CacheWorld world(px4(), files);
        losesTheFirstHash(world, most);
        changesUnseen(world, {1});
        checkWhole(world, world.loadFrom(From::Vehicle), 2);
        CHECK(world.entry("P0050").bits == bitsOf(1001.f));
        CHECK(files.writes == 1);
    }
}

TEST_CASE("the first hash of PX4 is lost and nothing changes: the list goes with the last one, and is read once (#231)")
{
    Files files;
    CacheWorld world(px4(), files);
    losesTheFirstHash(world);
    checkWhole(world, world.loadFrom(From::Vehicle), 1);
    CHECK(files.writes == 1);
}

TEST_CASE("the first hash of PX4 is lost, and it covers others than we think: read twice, and complete when the hash stays (#231)")
{
    for (const bool changes : {false, true}) {
        CAPTURE(changes);
        ParamVehicle vehicle = px4();
        vehicle.notInHash.insert("P0060");
        Files files;
        CacheWorld world(vehicle, files);
        losesTheFirstHash(world);               // of the second list too: the last hash of the one before is as good
        changesUnseen(world, changes ? std::set<int>{2} : std::set<int>{});
        checkWhole(world, world.loadFrom(From::Vehicle), changes ? 3 : 2);
    }
}

TEST_CASE("the first hash of PX4 is always lost and a value changes unseen in every list: not complete (#231)")
{
    Files files;
    CacheWorld world(px4(), files);
    losesTheFirstHash(world);
    changesUnseen(world, {1, 2, 3});
    CHECK(world.loadFrom(From::Vehicle).state == State::Incomplete);
    CHECK(world.vehicle.lists == 3);
    CHECK(files.writes == 0);
}

TEST_CASE("the first hash of PX4 is lost, and somebody asks for it in the middle of the list: that one is not the first (#231)")
{
    Files files;
    CacheWorld world(px4(), files);
    losesTheFirstHash(world, 1);
    changesUnseen(world, {1});
    const auto change = world.meanwhile;
    bool asked = false;
    world.meanwhile = [&]() {
        change();
        if (!asked && world.entry("P0050").bits == bitsOf(1001.f)) {
            asked = true;
            world.vehicle.names.push_back("_HASH_CHECK");       // by another station: the answer comes to all
            world.wire->handler->received(Vehicle::bytes(world.vehicle.hashNow()));
        }
    };
    checkWhole(world, world.loadFrom(From::Vehicle), 2);
    CHECK(asked);
}

TEST_CASE("only from the store: complete when the hash is the same, and the whole list is never asked for")
{
    Files files = known();
    for (const int what : {0, 1, 2, 3, 4, 5, 6}) {
        CAPTURE(what);
        Files own = what == 2 ? Files() : files;
        CacheWorld world(px4(), own);
        world.vehicle.armed = true;
        if (what == 1) {                        // it has changed since
            world.entry("P0010").bits = bitsOf(77.f);
        } else if (what == 3) {                 // no answer to the question for the hash
            world.toApp = [](const auto &message) { return isHash(message) ? 0 : 1; };
        } else if (what == 4) {                 // it changes while the others are read
            world.meanwhile = [&]() {
                if (!world.vehicle.names.empty() && world.vehicle.names.back() != "_HASH_CHECK") {
                    world.entry("P0010").bits = bitsOf(77.f);
                }
            };
        } else if (what == 5) {                 // the vehicle does not know one of them any more
            std::erase_if(world.vehicle.table, [](const auto &one) { return one.name == "CAL_BARO0_OFF"; });
        } else if (what == 6) {                 // no answer to the question for the last hash
            world.toApp = [hashes = 0](const auto &message) mutable { return isHash(message) && ++hashes > 1 ? 0 : 1; };
        }
        const auto status = world.loadFrom(From::CacheOnly);
        CHECK(world.vehicle.lists == 0);
        CHECK(world.vehicle.reads.empty());
        if (what == 0) {
            CHECK(status.state == State::Complete);
            CHECK(status.fromCache);
            CHECK(world.right());
            continue;
        }
        CHECK(status.state == State::Incomplete);
        CHECK_FALSE(status.why.empty());
        CHECK_FALSE(status.whole);
        CHECK(world.params.list(1).empty());    // nobody knows whether they are right
        world.run(30s);
        CHECK(world.vehicle.lists == 0);
        world.toApp = [](const auto &) { return 1; };
        CHECK(world.loadFrom(From::Vehicle).state == State::Complete);
        CHECK(world.right());
    }
}

TEST_CASE("only from the store, and an ArduPilot, which has none: said at once, and nothing is asked for")
{
    Files files;
    CacheWorld world(ParamVehicle(MAV_AUTOPILOT_ARDUPILOTMEGA, 50), files);
    CHECK(world.loadFrom(From::CacheOnly).state == State::Incomplete);
    CHECK(world.vehicle.lists == 0);
}
